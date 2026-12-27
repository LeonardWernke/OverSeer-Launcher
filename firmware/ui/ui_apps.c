#include "ui_priv.h"
#include "app_manager/app_rules.h"
#include "vault/card_file.h"
#include "vault/vault.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_manager/app_wide.h"
#include "app_manager/app_catalog_logic.h"
#include "network_manager/network_manager.h"
#include "rlp_brand.h"
#include "storage_manager/storage_manager.h"
#include "system_manager/destruct.h"
#include "update_manager/update_manager.h"
#include "web_ui/web_server.h"

/* Single-page caches only (never buffer full catalog or directory listings statically). */
static rlp_sd_fw_entry_t s_apps_page[UI_PER_MAX];
static size_t            s_apps_page_cnt = 0;
static size_t            s_apps_total    = 0;
static uint16_t          s_apps_pg       = 0;
static rlp_sd_fw_entry_t s_sel_app;
static bool              s_apps_dirty    = true;

static rlp_cat_item_t    s_cat_page[UI_PER_MAX];
static size_t            s_cat_page_cnt  = 0;
static uint16_t          s_cat_total     = 0;
static uint8_t           s_cat_api_pg    = 1U;
static uint8_t           s_cat_sub_pg    = 0U;
#if RLP_HAS_APP_FIX
static rlp_cat_order_t   s_cat_order     = RLP_CAT_PICKS;
#else
static rlp_cat_order_t   s_cat_order     = RLP_CAT_BY_DOWNLOADS;
#endif
static char              s_cat_query[48];
static bool              s_cat_searching = false;
static rlp_cat_state_t   s_cat_prev_st   = RLP_CAT_IDLE;
static rlp_cat_item_t    s_sel_cat;
static rlp_cat_version_t s_ver_page[UI_PER_MAX];
static size_t            s_ver_cnt       = 0;
static uint8_t           s_ver_pg        = 0;
static uint8_t           s_ver_total     = 0;
static uint8_t           s_ver_sel       = 0;
static rlp_view_t        s_ver_back      = RLP_VIEW_GET_APPS;

typedef struct {
    char fid[40];
    char version[24];
    char date[11];
    bool available;
} app_upd_cache_t;
static app_upd_cache_t   s_app_upd;
static char              s_mgr_fid[40];
static bool              s_mgr_has_origin  = false;

static char              s_fm_dir[RLP_FM_PATH_MAX + 1U] = "/sdcard";
static rlp_fm_entry_t    s_fm_page[UI_PER_MAX];
static size_t            s_fm_page_cnt   = 0;
static size_t            s_fm_total      = 0;
static uint16_t          s_fm_pg         = 0;
static rlp_fm_entry_t    s_sel_file;
static bool              s_fm_mkdir_open = false;
static bool              s_fm_ren_open   = false;
static bool              s_clip_active   = false;
static bool              s_clip_move     = false;
static char              s_clip_path[RLP_FM_PATH_MAX + 1U];

static bool is_bin_name(const char *name) {
    if (!name) return false;
    size_t len = strlen(name);
    return len >= 4U && name[len - 4U] == '.' &&
           ui_ascii_lower(name[len - 3U]) == 'b' &&
           ui_ascii_lower(name[len - 2U]) == 'i' &&
           ui_ascii_lower(name[len - 1U]) == 'n';
}

static bool join_path(char *out, size_t cap, const char *dir, const char *name) {
    if (!out || cap == 0U || !dir || !name) return false;
    size_t dlen = strlen(dir);
    int n = (dlen > 0U && dir[dlen - 1U] == '/')
            ? snprintf(out, cap, "%s%s", dir, name)
            : snprintf(out, cap, "%s/%s", dir, name);
    return n > 0 && (size_t)n < cap;
}

static void fmt_bytes(char *out, size_t cap, uint32_t bytes) {
    if (bytes >= 1024U * 1024U) {
        snprintf(out, cap, "%lu.%lu MB",
                 (unsigned long)(bytes / (1024U * 1024U)),
                 (unsigned long)(((bytes % (1024U * 1024U)) * 10U) / (1024U * 1024U)));
    } else if (bytes >= 1024U) {
        snprintf(out, cap, "%lu KB", (unsigned long)(bytes / 1024U));
    } else {
        snprintf(out, cap, "%lu B", (unsigned long)bytes);
    }
}

/* =========================================================================
 * MY APPS SCAN HELPER (transient heap buffer; keeps only 1 page in static RAM)
 * ========================================================================= */
static uint8_t entry_rank(const rlp_sd_fw_entry_t *e) { return e->installed ? 0U : (rlp_rule_get(e->name) & RLP_RULE_PIN) ? 1U : 2U; }

static void sort_sd_entries(rlp_sd_fw_entry_t *arr, size_t n) {
    for (size_t i = 1U; i < n; ++i) {
        rlp_sd_fw_entry_t key = arr[i];
        const uint8_t rank = entry_rank(&key);
        size_t j = i;
        while (j > 0U) {
            const rlp_sd_fw_entry_t *prev = &arr[j - 1U];
            const uint8_t before = entry_rank(prev);
            bool after = rank < before || (rank == before && ui_str_cmp_ci(prev->name, key.name) > 0);
            if (!after) break;
            arr[j] = *prev;
            j--;
        }
        arr[j] = key;
    }
}

static void load_apps_page(bool force_mount) {
    /* The card is in use: only read it again. Stopping the job first could block the screen for seconds. */
    if (rlp_dl_busy() || rlp_upd_busy()) force_mount = false;
    s_apps_page_cnt = 0;
    s_apps_total = 0;
    rlp_sd_fw_entry_t *tmp = (rlp_sd_fw_entry_t *)malloc(sizeof(rlp_sd_fw_entry_t) * RLP_SD_FW_MAX_FILES);
    if (!tmp) return;

    uint32_t skipped = 0;
    size_t n = 0;
    if (force_mount) {
        esp_err_t err = rlp_sd_fw_rescan_mount(tmp, RLP_SD_FW_MAX_FILES, &n, &skipped);
        if (err == ESP_ERR_INVALID_STATE) {
            ui_show_toast("Wait for current job");
        } else if (err != ESP_OK) {
            n = 0;
            ui_show_toast("No SD card found");
        } else {
            ui_show_toast("Card rescanned");
        }
    } else {
        n = rlp_sd_fw_scan(tmp, RLP_SD_FW_MAX_FILES, &skipped);
    }

    sort_sd_entries(tmp, n);
    s_apps_total = n;
    uint8_t per = ui_per_page();
    uint16_t n_pages = n > 0U ? (uint16_t)((n + per - 1U) / per) : 1U;
    if (s_apps_pg >= n_pages) s_apps_pg = 0;
    size_t first = (size_t)s_apps_pg * per;
    for (size_t i = 0; i < per && (first + i) < n; ++i) {
        s_apps_page[i] = tmp[first + i];
        s_apps_page_cnt++;
    }
    free(tmp);
    s_apps_dirty = false;
}

static void load_fm_page(void) {
    uint8_t per = ui_per_page();
    bool only_bin = (rlp_pref_get(RLP_PREF_ALL_FILES) == 0U);
    s_fm_total = 0;
    s_fm_page_cnt = rlp_fm_list(s_fm_dir, (size_t)s_fm_pg * per, s_fm_page, per, only_bin, &s_fm_total);
    uint16_t n_pages = s_fm_total > 0U ? (uint16_t)((s_fm_total + per - 1U) / per) : 1U;
    if (s_fm_pg >= n_pages && s_fm_pg > 0U) {
        s_fm_pg = (uint16_t)(n_pages - 1U);
        s_fm_page_cnt = rlp_fm_list(s_fm_dir, (size_t)s_fm_pg * per, s_fm_page, per, only_bin, &s_fm_total);
    }
}

static void load_cat_slice(void) {
    uint8_t per = ui_per_page();
    s_cat_page_cnt = rlp_cat_items(s_cat_page, (size_t)s_cat_sub_pg * per, per, &s_cat_total);
}

static void load_cat_list_req(void) {
#if RLP_HAS_APP_FIX
    if (s_cat_order == RLP_CAT_PICKS && !RLP_BOARD_TUNED) s_cat_order = RLP_CAT_BY_DOWNLOADS;
    if (s_cat_order == RLP_CAT_PICKS) {
        s_cat_prev_st = RLP_CAT_READY;
        rlp_cat_load_list(s_cat_query, s_cat_order, s_cat_api_pg);
        load_cat_slice();
        return;
    }
#endif
    if (!rlp_net_is_connected()) return;
    s_cat_prev_st = RLP_CAT_LOADING;
    s_cat_page_cnt = 0;
    rlp_cat_load_list(s_cat_query, s_cat_order, s_cat_api_pg);
}

static void load_ver_slice(void) {
    uint8_t per = 1U;
    /* Count the versions. The entry after the shown one serves as scratch space. */
    s_ver_total = 0;
    while (s_ver_total < RLP_CAT_MAX_VERSIONS && rlp_cat_versions(&s_ver_page[per], s_ver_total, 1U) == 1U) s_ver_total++;
    s_ver_cnt = rlp_cat_versions(s_ver_page, (size_t)s_ver_pg * per, per);
    if (s_ver_sel >= s_ver_cnt) s_ver_sel = 0;
}

static bool is_cat_view(rlp_view_t v) {
    return v == RLP_VIEW_GET_APPS || v == RLP_VIEW_GET_APP_DETAIL ||
           v == RLP_VIEW_GET_APP_INFO || v == RLP_VIEW_APP_MANAGE;
}

static void sync_app_upd_cache(void) {
    rlp_inst_origin_t org;
    if (!rlp_inst_app_origin(&org)) {
        memset(&s_app_upd, 0, sizeof(s_app_upd));
        return;
    }
    if (s_app_upd.fid[0] != '\0' &&
        (strcmp(s_app_upd.fid, org.fid) != 0 ||
         (s_app_upd.available && !rlp_cat_is_newer(org.date, s_app_upd.date)))) {
        memset(&s_app_upd, 0, sizeof(s_app_upd));
    }
}

static const char *ver_fit_word(const rlp_cat_version_t *v, bool *out_no_data, bool *out_too_big);

static bool find_newest_version(rlp_cat_version_t *out, bool *out_no_data, bool *out_too_big,
                                bool only_fitting) {
    rlp_cat_version_t v;
    bool found = false;
    bool best_nd = false, best_tb = false;
    for (size_t i = 0; i < RLP_CAT_MAX_VERSIONS; ++i) {
        if (rlp_cat_versions(&v, i, 1U) == 0U) break;
        bool nd = false, tb = false;
        ver_fit_word(&v, &nd, &tb);
        if (only_fitting && tb) continue;
        if (!found || strcmp(v.date, out->date) > 0) {
            *out = v;
            best_nd = nd;
            best_tb = tb;
            found = true;
        }
    }
    if (out_no_data) *out_no_data = found ? best_nd : false;
    if (out_too_big) *out_too_big = found ? best_tb : false;
    return found;
}

static void resolve_manage_app(void) {
    s_mgr_fid[0] = '\0';
    s_mgr_has_origin = false;
    rlp_inst_origin_t org;
    if (rlp_inst_app_origin(&org) && org.fid[0] != '\0') {
        s_mgr_has_origin = true;
        snprintf(s_mgr_fid, sizeof(s_mgr_fid), "%.39s", org.fid);
        return;
    }
    char name[RLP_INST_NAME_MAX + 1U];
    if (rlp_inst_app_name(name, sizeof(name))) {
        const char *fid = rlp_cat_fid_by_name(name);
        if (fid) snprintf(s_mgr_fid, sizeof(s_mgr_fid), "%.39s", fid);
    }
}

/* =========================================================================
 * DOWNLOADS
 * ========================================================================= */
static uint8_t    s_dl_pg = 0;
static uint32_t   s_dl_sig = 0;
static rlp_view_t s_dl_back = RLP_VIEW_HOME;
static uint16_t   s_dl_id[UI_PER_MAX];
static lv_obj_t  *s_dl_sub[UI_PER_MAX]; /* Valid only while the view is open */

static uint32_t dl_sig(const rlp_dl_item_t *it, size_t n) {
    uint32_t h = (uint32_t)n;
    for (size_t i = 0; i < n; ++i) h = h * 31U + it[i].id * 8U + (uint32_t)it[i].state;
    return h;
}

static void dl_sub(char *out, size_t cap, const rlp_dl_item_t *it) {
    if (it->state != RLP_DL_RUNNING) snprintf(out, cap, "%s", it->msg);
    else if (it->total_kb > 0U) {
        snprintf(out, cap, "%u%%  %lu / %lu KB", (unsigned)it->pct, (unsigned long)it->done_kb, (unsigned long)it->total_kb);
    } else snprintf(out, cap, "%s", it->done_kb > 0U ? it->msg : "Connecting...");
}

static void tick_downloads(void) {
    char m[80];
    if (rlp_dl_take_event(m, sizeof(m))) {
        ui_show_toast(m);
        s_apps_dirty = true;
        rlp_upd_files_changed();
        if (g_view == RLP_VIEW_APPS) ui_open_view(RLP_VIEW_APPS);
    }
    static uint32_t s_at = 0;
    if (g_view != RLP_VIEW_DOWNLOADS || lv_tick_get() - s_at < 500U) return;
    s_at = lv_tick_get();
    rlp_dl_item_t *it = malloc(sizeof(*it) * RLP_DL_MAX);
    if (!it) return;
    const size_t n = rlp_dl_list(it, RLP_DL_MAX);
    const bool same = dl_sig(it, n) == s_dl_sig;
    const uint8_t per = ui_per_page();
    for (size_t i = 0; same && i < per && s_dl_pg * per + i < n; ++i) {
        char t[64];
        dl_sub(t, sizeof(t), &it[s_dl_pg * per + i]);
        if (s_dl_sub[i] && strcmp(lv_label_get_text(s_dl_sub[i]), t) != 0) ui_set_san(s_dl_sub[i], t);
    }
    free(it);
    if (!same) ui_open_view(RLP_VIEW_DOWNLOADS);
}

static void on_dl_prev(lv_event_t *e) { (void)e; if (s_dl_pg > 0U) s_dl_pg--; ui_open_view(RLP_VIEW_DOWNLOADS); }
static void on_dl_next(lv_event_t *e) { (void)e; s_dl_pg++; ui_open_view(RLP_VIEW_DOWNLOADS); }

static void on_dl_clear(lv_event_t *e) {
    (void)e;
    rlp_dl_clear_ended();
    ui_open_view(RLP_VIEW_DOWNLOADS);
}

static void on_dl_x(lv_event_t *e) {
    rlp_dl_cancel(s_dl_id[(uintptr_t)lv_event_get_user_data(e)]);
    ui_open_view(RLP_VIEW_DOWNLOADS);
}

/* Failed: try again. Finished: to the app. */
static void on_dl_row(lv_event_t *e) {
    const uint16_t id = s_dl_id[(uintptr_t)lv_event_get_user_data(e)];
    if (rlp_dl_retry(id) == ESP_OK) {
        ui_open_view(RLP_VIEW_DOWNLOADS);
        return;
    }
    rlp_dl_item_t *it = malloc(sizeof(*it) * RLP_DL_MAX);
    const size_t n = it ? rlp_dl_list(it, RLP_DL_MAX) : 0U;
    bool done = false;
    for (size_t i = 0; i < n; ++i) if (it[i].id == id && it[i].state == RLP_DL_DONE) done = true;
    free(it);
    if (done) ui_open_view(RLP_VIEW_APPS);
}

void ui_render_downloads(void) {
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Downloads", s_dl_back, true, &cw, &ch);
    const lv_coord_t nav_y = ch - ui_btn_h() - 4;
    const uint8_t per = ui_per_page();
    rlp_dl_item_t *it = malloc(sizeof(*it) * RLP_DL_MAX);
    const size_t n = it ? rlp_dl_list(it, RLP_DL_MAX) : 0U;
    s_dl_sig = dl_sig(it, n);
    rlp_dl_mark_seen();
    memset(s_dl_sub, 0, sizeof(s_dl_sub));
    if (n == 0U) {
        free(it);
        ui_empty_state(body, 6, cw, ch - 12, "No downloads. Finished apps are in My apps.",
                       "My apps", ui_on_nav, (void *)(uintptr_t)RLP_VIEW_APPS);
        return;
    }
    const uint16_t pages = (uint16_t)((n + per - 1U) / per);
    if (s_dl_pg >= pages) s_dl_pg = (uint8_t)(pages - 1U);
    const lv_coord_t rh = ui_is_big() ? 56 : 44;
    for (size_t i = 0; i < per && s_dl_pg * per + i < n; ++i) {
        const rlp_dl_item_t *d = &it[s_dl_pg * per + i];
        ui_row_t r;
        memset(&r, 0, sizeof(r));
        snprintf(r.title, sizeof(r.title), "%.39s", d->name);
        dl_sub(r.sub, sizeof(r.sub), d);
        if (d->state == RLP_DL_FAILED) {
            snprintf(r.tag, sizeof(r.tag), "Try again");
            r.danger_tag = true;
        }
        const lv_coord_t y = 6 + (lv_coord_t)i * (rh + UI_GAP);
        lv_obj_t *row = ui_row_btn(body, 0, y, cw - rh - UI_GAP, rh, &r, on_dl_row, (void *)(uintptr_t)i);
        s_dl_sub[i] = lv_obj_get_child(row, -1); /* The small text is the last one */
        ui_btn_surface(body, cw - rh, y, rh, rh, LV_SYMBOL_CLOSE, on_dl_x, (void *)(uintptr_t)i);
        s_dl_id[i] = d->id;
    }
    free(it);
    ui_pager(body, nav_y, cw, s_dl_pg, pages, on_dl_prev, on_dl_next, "Clear", on_dl_clear, false);
}

void ui_apps_on_leave(rlp_view_t prev, rlp_view_t next) {
    if (is_cat_view(prev) && !is_cat_view(next)) {
        rlp_cat_release();
        s_cat_prev_st = RLP_CAT_IDLE;
        s_cat_page_cnt = 0;
        s_ver_cnt = 0;
    }
    if (prev == RLP_VIEW_FIND) ui_find_left();
    if (prev == RLP_VIEW_HOME && next != RLP_VIEW_HOME) {
        g_autostart_active = false;
    }
    if (prev == RLP_VIEW_FILES && next != RLP_VIEW_FILES) {
        s_fm_mkdir_open = false;
    }
    if (prev == RLP_VIEW_FILE_SHEET && next != RLP_VIEW_FILE_SHEET) {
        s_fm_ren_open = false;
    }
}

void ui_apps_on_enter(rlp_view_t v, rlp_view_t prev) {
    if (v == RLP_VIEW_DOWNLOADS && prev != RLP_VIEW_DOWNLOADS) {
        s_dl_pg = 0;
        s_dl_back = is_cat_view(prev) ? RLP_VIEW_GET_APPS : prev == RLP_VIEW_APPS ? RLP_VIEW_APPS : RLP_VIEW_HOME;
    }
    if (v == RLP_VIEW_APPS && (prev != RLP_VIEW_APPS || s_apps_dirty)) {
        if (!rlp_inst_is_busy()) load_apps_page(false);
    } else if (v == RLP_VIEW_GET_APPS && prev != RLP_VIEW_GET_APPS && prev != RLP_VIEW_GET_APP_DETAIL) {
        s_cat_searching = false;
        s_cat_api_pg = 1U;
        s_cat_sub_pg = 0U;
        if (rlp_net_is_connected()) load_cat_list_req();
    } else if (v == RLP_VIEW_GET_APPS && prev == RLP_VIEW_GET_APP_DETAIL) {
        if (rlp_net_is_connected()) {
            char msg[48];
            if (rlp_cat_state(msg, sizeof(msg)) == RLP_CAT_READY) {
                load_cat_slice();
                if (s_cat_page_cnt == 0U) load_cat_list_req();
            } else {
                load_cat_list_req();
            }
        }
    } else if (v == RLP_VIEW_GET_APP_DETAIL && prev != RLP_VIEW_GET_APP_DETAIL &&
               prev != RLP_VIEW_GET_APP_INFO) {
        s_ver_pg = 0;
        s_ver_sel = 0;
        s_ver_cnt = 0;
        if (prev == RLP_VIEW_APP_MANAGE && strcmp(s_mgr_fid, s_sel_cat.fid) == 0 &&
            rlp_cat_state(NULL, 0) == RLP_CAT_READY) {
            s_cat_prev_st = RLP_CAT_READY;
            load_ver_slice();
        } else {
            rlp_cat_load_versions(s_sel_cat.fid);
            if (rlp_cat_state(NULL, 0) == RLP_CAT_READY) {
                s_cat_prev_st = RLP_CAT_READY;
                load_ver_slice();
            } else {
                s_cat_prev_st = RLP_CAT_LOADING;
            }
        }
    } else if (v == RLP_VIEW_APP_MANAGE && prev != RLP_VIEW_APP_MANAGE) {
        resolve_manage_app();
        if (prev == RLP_VIEW_GET_APP_DETAIL && strcmp(s_mgr_fid, s_sel_cat.fid) == 0 &&
            rlp_cat_state(NULL, 0) == RLP_CAT_READY) {
            s_cat_prev_st = RLP_CAT_READY;
        } else if (s_mgr_fid[0] != '\0' && rlp_net_is_connected()) {
            if (rlp_cat_load_versions(s_mgr_fid) == ESP_OK) s_cat_prev_st = rlp_cat_state(NULL, 0);
            else s_cat_prev_st = RLP_CAT_FAILED;
        } else {
            s_cat_prev_st = RLP_CAT_IDLE;
        }
    } else if (v == RLP_VIEW_FILES) {
        load_fm_page();
    }
}

static void tick_app_upd(const rlp_inst_status_t *ist, const rlp_bkp_status_t *bks) {
    /* The check waits while the user reads the app list, which needs the network too. */
    rlp_upd_tick(!g_autostart_active && !ist->busy && !bks->restoring && !is_cat_view(g_view) &&
                 rlp_update_get_active_op() == RLP_FLASH_OP_NONE);
    if (!rlp_upd_take_event()) return;
    rlp_inst_origin_t org;
    if (rlp_inst_app_origin(&org) && rlp_upd_of_installed(org.fid, s_app_upd.version, s_app_upd.date)) {
        snprintf(s_app_upd.fid, sizeof(s_app_upd.fid), "%.39s", org.fid);
        s_app_upd.available = true;
    }
    if (g_view == RLP_VIEW_HOME || g_view == RLP_VIEW_APPS) g_refresh_view = true;
}

/* =========================================================================
 * TICK HOOK (install progress, catalog polling, file jobs)
 * ========================================================================= */
void ui_apps_tick_fast(void) {
    rlp_inst_status_t ist;
    rlp_inst_get_status(&ist);
    rlp_bkp_status_t bks;
    rlp_launcher_bkp_get_status(&bks);

    if (g_view == RLP_VIEW_INSTALL) {
        if (ist.busy || bks.restoring) {
            uint8_t pct = bks.restoring ? bks.pct : ist.pct;
            const char *msg = bks.restoring ? bks.msg : ist.msg;
            if (g_prog_bar) ui_bar_set(g_prog_bar, pct);
            if (g_prog_pct) lv_label_set_text_fmt(g_prog_pct, "%u%%", (unsigned)(pct > 100U ? 100U : pct));
            if (g_prog_msg && msg[0]) ui_set_san(g_prog_msg, msg);
            if (g_prog_kb && !bks.restoring) {
                if (ist.total_kb > 0U) {
                    lv_label_set_text_fmt(g_prog_kb, "%lu / %lu KB",
                                          (unsigned long)ist.done_kb, (unsigned long)ist.total_kb);
                } else if (ist.done_kb > 0U) {
                    lv_label_set_text_fmt(g_prog_kb, "%lu KB", (unsigned long)ist.done_kb);
                }
            }
        } else if (g_was_inst_busy || g_was_bkp_restoring) {
            g_last_inst_ok = g_was_bkp_restoring ? (bks.last_err == ESP_OK) : ist.done_ok;
            snprintf(g_last_inst_msg, sizeof(g_last_inst_msg), "%s",
                     g_was_bkp_restoring ? bks.msg : ist.msg);
            snprintf(g_last_inst_name, sizeof(g_last_inst_name), "%s",
                     g_was_bkp_restoring ? "Launcher backup" : ist.name);
            s_apps_dirty = true;
            if (g_last_inst_ok) {
                memset(&s_app_upd, 0, sizeof(s_app_upd));
                rlp_upd_files_changed();
            }
            if (g_was_bkp_restoring && bks.last_err == ESP_ERR_INVALID_VERSION) ui_vault_old_launcher(false);
            else ui_open_view(RLP_VIEW_INSTALL);
        }
    }
    g_was_inst_busy = ist.busy;
    g_was_bkp_restoring = bks.restoring;

    rlp_fm_status_t fms;
    rlp_fm_get_status(&fms);
    if (g_view == RLP_VIEW_FILES) {
        if (fms.busy && g_prog_bar) {
            ui_bar_set(g_prog_bar, fms.pct);
            if (g_prog_pct) lv_label_set_text_fmt(g_prog_pct, "%u%%", (unsigned)fms.pct);
            if (g_prog_msg && fms.msg[0]) ui_set_san(g_prog_msg, fms.msg);
        } else if (g_was_fm_busy != fms.busy) {
            if (fms.msg[0]) ui_show_toast(fms.msg);
            s_apps_dirty = true;
            ui_open_view(RLP_VIEW_FILES);
        }
    } else if (g_was_fm_busy && !fms.busy) {
        s_apps_dirty = true;
        if (fms.msg[0]) ui_show_toast(fms.msg);
        if (g_view == RLP_VIEW_APP_DETAIL || g_view == RLP_VIEW_FILE_SHEET) {
            ui_open_view(g_view == RLP_VIEW_APP_DETAIL ? RLP_VIEW_APPS : RLP_VIEW_FILES);
        }
    }
    g_was_fm_busy = fms.busy;

    if (is_cat_view(g_view) && rlp_net_is_connected()) {
        char msg[48];
        rlp_cat_state_t st = rlp_cat_state(msg, sizeof(msg));
        if (st != s_cat_prev_st) {
            s_cat_prev_st = st;
            if (st == RLP_CAT_READY) {
                if (g_view == RLP_VIEW_GET_APPS) load_cat_slice();
                else if (g_view == RLP_VIEW_GET_APP_DETAIL) load_ver_slice();
            }
            ui_open_view(g_view);
        }
    }

    tick_app_upd(&ist, &bks);
    tick_downloads();
}

/* =========================================================================
 * HOME
 * ========================================================================= */
static void on_home_start(lv_event_t *e) {
    (void)e;
    ui_launch_installed_app();
}

static void on_autostart_stay(lv_event_t *e) {
    (void)e;
    ui_autostart_cancel();
}

static void on_home_status(lv_event_t *e) {
    (void)e;
    rlp_gh_status_t gs;
    rlp_gh_get_status(&gs);
    if (gs.update_available) ui_open_view(RLP_VIEW_UPDATE_PROMPT);
    else ui_open_view(RLP_VIEW_WEB_ACCESS);
}

void ui_render_home(void) {
    ui_palette_t p = ui_pal();
    bool big = ui_is_big();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame(RLP_BRAND_NAME, RLP_VIEW_HOME, false, &cw, &ch);
    bool has_app = ui_get_installed_app_display(g_ui_app_name, sizeof(g_ui_app_name));

    if (g_autostart_active && has_app) {
        lv_obj_t *c = ui_panel(body, 0, 8, cw, ch - 16, &p);
        lv_coord_t iw = cw - 16;

        lv_obj_t *sq = ui_letter_sq(c, 48, g_ui_app_name[0], ui_letter_color(g_ui_app_name));
        lv_obj_set_pos(sq, (iw - 48) / 2, 4);

        char msg[88];
        snprintf(msg, sizeof(msg), "Starts %s in %u s", g_ui_app_name, (unsigned)g_autostart_left);
        lv_obj_t *ml = ui_label(c, 0, 60, iw, &lv_font_montserrat_14, p.text, msg);
        if (ui_is_tall()) lv_label_set_long_mode(ml, LV_LABEL_LONG_WRAP);
        else ui_one_line(ml, &lv_font_montserrat_14);
        lv_obj_set_style_text_align(ml, LV_TEXT_ALIGN_CENTER, 0);

        ui_btn_accent(c, 8, ui_is_tall() ? 124 : 92, iw - 16, 56, "Stay here", on_autostart_stay, NULL);

        lv_obj_t *ht = ui_label(c, 0, ch - 46, iw, UI_FONT_S, p.muted,
                                "Tap anywhere to cancel");
        lv_obj_set_style_text_align(ht, LV_TEXT_ALIGN_CENTER, 0);
        return;
    }

    /* Upright: the button goes below the name, not beside it. */
    const bool tall = ui_is_tall();
    lv_coord_t hero_h = tall ? 118 : big ? 64 : 72;
    lv_obj_t *hero = ui_panel(body, 0, 4, cw, hero_h, &p);
    lv_coord_t iw = cw - 16;

    if (has_app) {
        sync_app_upd_cache();
        lv_coord_t sbw = tall ? iw : big ? 92 : 84;
        lv_coord_t tap_w = tall ? iw : iw - sbw - 6;

        lv_obj_t *tap = lv_btn_create(hero);
        lv_obj_set_size(tap, tap_w, tall ? 48 : hero_h - 16);
        lv_obj_set_pos(tap, 0, 0);
        lv_obj_set_style_bg_opa(tap, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(tap, lv_color_hex(ui_mix_rgb(p.surface, p.accent, 18)), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(tap, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(tap, 0, 0);
        lv_obj_set_style_radius(tap, 0, 0);
        lv_obj_set_style_shadow_width(tap, 0, 0);
        lv_obj_set_style_pad_all(tap, 0, 0);
        lv_obj_clear_flag(tap, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(tap, ui_on_nav, LV_EVENT_CLICKED, (void *)(uintptr_t)RLP_VIEW_APP_MANAGE);

        lv_obj_t *sq = ui_letter_sq(tap, 44, g_ui_app_name[0], ui_letter_color(g_ui_app_name));
        lv_obj_align(sq, LV_ALIGN_LEFT_MID, 0, 0);

        lv_coord_t tw = tap_w - 52;
        lv_obj_t *nm = ui_label(tap, 52, big ? 4 : 8, tw, &lv_font_montserrat_14, p.text, g_ui_app_name);
        ui_one_line(nm, &lv_font_montserrat_14);
        bool upd_rdy = s_app_upd.available;
        lv_obj_t *sub = ui_label(tap, 52, big ? 26 : 30, tw, UI_FONT_S,
                                 upd_rdy ? p.accent : p.muted,
                                 upd_rdy ? "Update ready" : "Tap to manage");
        ui_one_line(sub, UI_FONT_S);

        lv_obj_t *sb = ui_btn_accent(hero, iw - sbw, 0, sbw, big ? 44 : 48,
                                     LV_SYMBOL_PLAY " Start", on_home_start, NULL);
        lv_obj_align(sb, tall ? LV_ALIGN_BOTTOM_MID : LV_ALIGN_RIGHT_MID, 0, 0);
    } else {
        memset(&s_app_upd, 0, sizeof(s_app_upd));
        lv_coord_t gbw = tall ? iw : 104;
        lv_coord_t tw = tall ? iw : iw - gbw - 8;
        lv_obj_t *em = ui_label(hero, 0, 0, tw, &lv_font_montserrat_14, p.text, "No app installed yet");
        lv_label_set_long_mode(em, LV_LABEL_LONG_WRAP);
        lv_obj_align(em, LV_ALIGN_LEFT_MID, 0, tall ? -26 : 0);
        lv_obj_t *gb = ui_btn_accent(hero, iw - gbw, 0, gbw, big ? 44 : 48,
                                     "Get apps", ui_on_nav, (void *)(uintptr_t)RLP_VIEW_GET_APPS);
        lv_obj_align(gb, tall ? LV_ALIGN_BOTTOM_MID : LV_ALIGN_RIGHT_MID, 0, 0);
    }

    const struct { const char *lbl; rlp_view_t v; } tiles[4] = {
        { LV_SYMBOL_PLAY " My apps",      RLP_VIEW_APPS },
        { LV_SYMBOL_DOWNLOAD " Get apps", RLP_VIEW_GET_APPS },
        { LV_SYMBOL_DIRECTORY " Files",   RLP_VIEW_FILES },
        { LV_SYMBOL_SETTINGS " Settings", RLP_VIEW_SETTINGS },
    };

    lv_coord_t ty = 4 + hero_h + UI_GAP;
    lv_coord_t tw = (cw - UI_GAP) / 2;
    lv_coord_t th = big ? 44 : 42;
    for (int i = 0; i < 4; ++i) {
        int col = i % 2;
        int row = i / 2;
        ui_btn_surface(body, col * (tw + UI_GAP), ty + row * (th + UI_GAP),
                       tw, th, tiles[i].lbl, ui_on_nav, (void *)(uintptr_t)tiles[i].v);
    }

    lv_coord_t foot_y = ty + 2 * th + UI_GAP + 4;
    rlp_gh_status_t gs;
    rlp_gh_get_status(&gs);
    rlp_net_status_t ns;
    rlp_net_get_status(&ns);
    char hssid[33], hpass[RLP_AP_PASS_MAX + 1], hip[16];
    bool hs_on = rlp_net_hotspot_info(hssid, hpass, hip);

    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    const char *foot_txt = "Pick an app to run it";
    uint32_t foot_col = p.muted;
    lv_event_cb_t foot_cb = NULL;
    void *foot_ud = NULL;
    if (dst.warn) {
        char lbuf[32];
        ui_destruct_fmt_left(lbuf, sizeof(lbuf), dst.left_min);
        snprintf(g_ui_fmt, sizeof(g_ui_fmt), "Check in: %s", lbuf);
        foot_txt = g_ui_fmt;
        foot_col = p.accent;
        foot_cb = ui_on_nav;
        foot_ud = (void *)(uintptr_t)RLP_VIEW_DESTRUCT;
    } else if (gs.update_available) {
        snprintf(g_ui_fmt, sizeof(g_ui_fmt), "Launcher update %s ready - tap to review", gs.available_tag);
        foot_txt = g_ui_fmt;
        foot_col = p.accent;
        foot_cb = on_home_status;
    } else if (rlp_web_is_running() && hs_on) {
        snprintf(g_ui_fmt, sizeof(g_ui_fmt), "Web: https://%s/  (hotspot)", hip);
        foot_txt = g_ui_fmt;
        foot_col = p.text;
        foot_cb = on_home_status;
    } else if (rlp_web_is_running() && ns.connected) {
        snprintf(g_ui_fmt, sizeof(g_ui_fmt), "Web: https://%s/", ns.ip);
        foot_txt = g_ui_fmt;
        foot_col = p.text;
        foot_cb = on_home_status;
    }

    lv_obj_t *fl = ui_label(body, 0, foot_y, cw, UI_FONT_S, foot_col, foot_txt);
    ui_note(fl);
    lv_obj_set_style_text_align(fl, LV_TEXT_ALIGN_CENTER, 0);
    if (foot_cb) {
        lv_obj_add_flag(fl, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(fl, 4);
        lv_obj_add_event_cb(fl, foot_cb, LV_EVENT_CLICKED, foot_ud);
    }
}

/* =========================================================================
 * MY APPS & DETAIL SHEET
 * ========================================================================= */
static void on_apps_prev(lv_event_t *e) {
    (void)e;
    if (s_apps_pg > 0U) s_apps_pg--;
    load_apps_page(false);
    ui_open_view(RLP_VIEW_APPS);
}

static void on_apps_next(lv_event_t *e) {
    (void)e;
    uint8_t per = ui_per_page();
    uint16_t n_pages = s_apps_total > 0U ? (uint16_t)((s_apps_total + per - 1U) / per) : 1U;
    if (s_apps_pg + 1U < n_pages) s_apps_pg++;
    load_apps_page(false);
    ui_open_view(RLP_VIEW_APPS);
}

static void on_apps_rescan(lv_event_t *e) {
    (void)e;
    s_apps_pg = 0;
    load_apps_page(true);
    ui_open_view(RLP_VIEW_APPS);
}

static void on_app_open_detail(lv_event_t *e) {
    size_t idx = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= s_apps_page_cnt) return;
    s_sel_app = s_apps_page[idx];
    ui_open_view(RLP_VIEW_APP_DETAIL);
}

static void start_sd_app_install(uint8_t flags);

static void on_app_play(lv_event_t *e) {
    size_t idx = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= s_apps_page_cnt) return;
    const rlp_sd_fw_entry_t *ent = &s_apps_page[idx];
    if (ent->installed) {
        ui_launch_installed_app();
        return;
    }
    char cur[RLP_INST_NAME_MAX + 1U];
    if (rlp_inst_app_name(cur, sizeof(cur)) && !rlp_sd_fw_has_installed()) {
        ui_palette_t p = ui_pal();
        if (!ui_confirm_tap(e, p.surface, p.text, "Tap?", "Current app has no copy on card")) return;
    }
    s_sel_app = *ent;
    start_sd_app_install(RLP_INST_F_START);
}

static void start_updates(const char *file) {
    const uint8_t n = rlp_upd_download(file);
    if (n == 0U) {
        ui_show_toast("The download list is full");
        return;
    }
    char m[48];
    snprintf(m, sizeof(m), "Downloading %u update%s", (unsigned)n, n == 1U ? "" : "s");
    ui_open_view(RLP_VIEW_DOWNLOADS);
    ui_show_toast(m);
}

static void on_apps_update(lv_event_t *e) {
    (void)e;
    start_updates(NULL);
}

void ui_render_apps(void) {
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("My apps", RLP_VIEW_HOME, true, &cw, &ch);
    const rlp_storage_info_t *st = rlp_storage_get_info();
    bool allow_unsign = rlp_sec_get_allow_unsigned_apps();
    lv_coord_t bh = ui_btn_h();
    lv_coord_t nav_y = ch - bh - 4;
    uint8_t per = ui_per_page();
    uint16_t n_pages = s_apps_total > 0U ? (uint16_t)((s_apps_total + per - 1U) / per) : 1U;

    if (!st->sd_ok) {
        ui_empty_state(body, 6, cw, nav_y - 12,
                       "No SD card found. Insert a card and tap Rescan.",
                       "Rescan", on_apps_rescan, NULL);
    } else if (s_apps_total == 0U) {
        ui_empty_state(body, 6, cw, nav_y - 12,
                       "No apps on the card yet. Download apps or copy .bin files to /firmware.",
                       "Get apps", ui_on_nav, (void *)(uintptr_t)RLP_VIEW_GET_APPS);
    } else {
        bool tall = ui_is_tall();
        lv_coord_t rh = ui_is_big() ? 56 : 44;
        for (size_t i = 0; i < s_apps_page_cnt; ++i) {
            const rlp_sd_fw_entry_t *ent = &s_apps_page[i];
            bool usable = ent->header_valid && !ent->too_big &&
                          (ent->installed || ent->has_sig || allow_unsign);
            ui_row_t r;
            memset(&r, 0, sizeof(r));
            ui_format_friendly_name(ent->name, r.title, sizeof(r.title));
            r.has_letter = true;
            r.letter = r.title[0] ? r.title[0] : 'A';
            r.letter_bg = ui_letter_color(ent->name);

            char sz[16];
            fmt_bytes(sz, sizeof(sz), ent->app_size ? ent->app_size : ent->size_bytes);
            if (ent->too_big) {
                snprintf(r.tag, sizeof(r.tag), "Too big");
                r.danger_tag = true;
            } else if (!ent->header_valid) {
                snprintf(r.tag, sizeof(r.tag), "Invalid");
                r.danger_tag = true;
            } else if (ent->installed) {
                if (!tall) {
                    snprintf(r.tag, sizeof(r.tag), "Installed");
                    r.accent_tag = true;
                }
            } else if (!ent->has_sig && !allow_unsign) {
                snprintf(r.tag, sizeof(r.tag), "Locked");
            } else if (!tall) {
                snprintf(r.tag, sizeof(r.tag), "Ready");
            }
            const bool upd = usable && rlp_upd_of_file(ent->name, NULL);
            if (upd && !tall) {
                snprintf(r.tag, sizeof(r.tag), "Update");
                r.accent_tag = true;
            }
            if (tall && upd) {
                snprintf(r.sub, sizeof(r.sub), "Update ready  %s", sz);
            } else if (tall && usable && ent->installed) {
                snprintf(r.sub, sizeof(r.sub), "Installed  %s", sz);
            } else {
                snprintf(r.sub, sizeof(r.sub), "%s  %s", sz, (rlp_rule_get(ent->name) & RLP_RULE_PIN) ? "Pinned"
                                                             : ent->has_sig ? "Signed" : "Unsigned");
            }
            lv_coord_t ry = 6 + (lv_coord_t)i * (rh + UI_GAP);
            lv_coord_t rw = usable ? (cw - rh - UI_GAP) : cw;
            ui_row_btn(body, 0, ry, rw, rh, &r, on_app_open_detail, (void *)(uintptr_t)i);
            if (usable) {
                if (ent->installed) {
                    ui_btn_accent(body, cw - rh, ry, rh, rh, LV_SYMBOL_PLAY, on_app_play, (void *)(uintptr_t)i);
                } else {
                    ui_btn_surface(body, cw - rh, ry, rh, rh, LV_SYMBOL_PLAY, on_app_play, (void *)(uintptr_t)i);
                }
            }
        }
    }

    const uint8_t upd = rlp_upd_count();
    char all[20];
    snprintf(all, sizeof(all), "Update %u", (unsigned)upd);
    ui_pager(body, nav_y, cw, s_apps_pg, n_pages, on_apps_prev, on_apps_next,
             upd > 0U ? all : "Rescan", upd > 0U ? on_apps_update : on_apps_rescan, upd > 0U);
}

static void start_sd_app_install(uint8_t flags) {
    char full[RLP_FM_PATH_MAX + 1U];
    if (!join_path(full, sizeof(full), "/sdcard/firmware", s_sel_app.name)) {
        ui_show_toast("Path too long");
        return;
    }
    esp_err_t err = rlp_inst_start_sd(full, flags);
    if (err == ESP_OK) {
        ui_open_view(RLP_VIEW_INSTALL);
    } else {
        ui_show_toast(err == ESP_ERR_INVALID_STATE ? "Busy: job running" : "Could not start install");
    }
}

static void on_detail_run(lv_event_t *e) {
    (void)e;
    if (s_sel_app.installed) {
        ui_launch_installed_app();
        return;
    }
    start_sd_app_install(RLP_INST_F_START);
}

static void on_detail_update(lv_event_t *e) {
    (void)e;
    start_updates(s_sel_app.name);
}

static void on_detail_nodata(lv_event_t *e) {
    (void)e;
    start_sd_app_install(RLP_INST_F_START | RLP_INST_F_NO_DATA);
}

static char       s_opt_name[RLP_INST_NAME_MAX + 1U];
static rlp_view_t s_opt_back;
static bool       s_opt_file; /* Opened from a file on the card, s_sel_app */

static void open_options(const char *name, rlp_view_t back) {
    snprintf(s_opt_name, sizeof(s_opt_name), "%s", name);
    s_opt_back = back;
    s_opt_file = back == RLP_VIEW_APP_DETAIL;
    ui_open_view(RLP_VIEW_APP_OPTIONS);
}

static void on_detail_options(lv_event_t *e) {
    (void)e;
    open_options(s_sel_app.name, RLP_VIEW_APP_DETAIL);
}

static void on_manage_options(lv_event_t *e) {
    (void)e;
    char name[RLP_INST_NAME_MAX + 1U];
    if (rlp_inst_app_name(name, sizeof(name))) open_options(name, RLP_VIEW_APP_MANAGE);
}

static void set_rule(uint8_t f) {
    const esp_err_t err = rlp_rule_set(s_opt_name, f);
    if (err != ESP_OK) ui_show_toast(err == ESP_ERR_NO_MEM ? "Too many blocked apps" : "Could not save");
    s_apps_dirty = true;
    ui_open_view(RLP_VIEW_APP_OPTIONS);
}

static void on_opt_pin(lv_event_t *e) {
    (void)e;
    set_rule(rlp_rule_get(s_opt_name) ^ RLP_RULE_PIN);
}

static void on_opt_radio(lv_event_t *e) {
    const uint8_t at = (uint8_t)(uintptr_t)lv_event_get_user_data(e), f = rlp_rule_get(s_opt_name);
    set_rule((uint8_t)((f & ~(3U << at)) | (((rlp_rule_radio(f, at) + 1U) % 3U) << at)));
}

static void on_detail_unlock(lv_event_t *e) {
    if (!ui_at_board()) return;
    ui_palette_t p = ui_pal();
    if (!ui_confirm_tap(e, p.accent, p.accent_fg, "Tap again", "Allows unsigned apps")) return;
    rlp_sec_set_allow_unsigned_apps(true);
    ui_show_toast("Unsigned apps on");
    g_refresh_view = true;
}

static void on_detail_delete(lv_event_t *e) {
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again", "Deletes file from card")) return;
    char full[RLP_FM_PATH_MAX + 1U];
    if (!join_path(full, sizeof(full), "/sdcard/firmware", s_sel_app.name)) {
        ui_show_toast("Path too long");
        return;
    }
    esp_err_t err = rlp_fm_start_delete(full);
    if (err == ESP_OK) {
        ui_show_toast("Deleting file...");
    } else {
        ui_show_toast("Could not delete file");
    }
}

void ui_render_app_detail(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("App details", RLP_VIEW_APPS, true, &cw, &ch);
    bool allow_unsign = rlp_sec_get_allow_unsigned_apps();
    bool locked = (!s_sel_app.installed && !s_sel_app.has_sig && !allow_unsign &&
                   !s_sel_app.too_big && s_sel_app.header_valid);

    ui_format_friendly_name(s_sel_app.name, g_ui_app_name, sizeof(g_ui_app_name));
    lv_obj_t *sq = ui_letter_sq(body, 40, g_ui_app_name[0], ui_letter_color(s_sel_app.name));
    lv_obj_set_pos(sq, 0, 6);

    lv_obj_t *nm = ui_label(body, 48, 6, cw - 48, &lv_font_montserrat_14, p.text, g_ui_app_name);
    ui_one_line(nm, &lv_font_montserrat_14);

    char sz[16];
    fmt_bytes(sz, sizeof(sz), s_sel_app.app_size ? s_sel_app.app_size : s_sel_app.size_bytes);
    const char *fit = s_sel_app.too_big ? "Too big"
                    : !s_sel_app.header_valid ? rlp_sd_fw_locate_err_str(s_sel_app.loc_err)
                    : s_sel_app.installed ? "Installed"
                    : locked ? "Locked (unsigned)"
                    : "Fits";
    lv_obj_t *meta = ui_label(body, 48, 26, cw - 48, UI_FONT_S, p.muted, "");
    ui_one_line(meta, UI_FONT_S);
    ui_set_san_fmt(meta, "%s  %s  %s", sz,
                   s_sel_app.app_version[0] ? s_sel_app.app_version : "No version", fit);

    const char *warn = locked
        ? "Unsigned apps are off. Turn on below to run this file."
        : "Warning: an app can read saved Wi-Fi passwords.";
    lv_obj_t *wl = ui_label(body, 0, 52, cw, UI_FONT_S, p.muted, warn);
    lv_label_set_long_mode(wl, LV_LABEL_LONG_WRAP);

    lv_coord_t bh = ui_btn_h();
    lv_coord_t y = ui_is_big() ? 92 : 90;
    if (locked) {
        ui_btn_accent(body, 0, y, cw, bh, "Allow unsigned apps", on_detail_unlock, NULL);
        y += bh + UI_GAP;
        ui_btn_danger(body, 0, y, cw, bh, "Delete file", on_detail_delete, NULL);
    } else if (s_sel_app.too_big || !s_sel_app.header_valid) {
        ui_btn_danger(body, 0, y, cw, bh, "Delete file", on_detail_delete, NULL);
    } else {
        char ver[24];
        const bool upd = rlp_upd_of_file(s_sel_app.name, ver);
        const lv_coord_t rw = upd ? (cw - UI_GAP) / 2 : cw;
        if (upd) {
            ui_btn_accent(body, rw + UI_GAP, y, cw - rw - UI_GAP, bh, "Update", on_detail_update, NULL);
            ui_set_san_fmt(wl, "Version %s is ready. The update replaces this file.", ver[0] ? ver : "?");
        }
        lv_obj_t *rb = ui_btn_accent(body, 0, y, rw, bh,
                                     s_sel_app.installed ? LV_SYMBOL_PLAY " Start" : LV_SYMBOL_PLAY " Run",
                                     on_detail_run, NULL);
        if (s_sel_app.too_big || !s_sel_app.header_valid) ui_disable_btn(rb);
        y += bh + UI_GAP;
        lv_coord_t hw = (cw - UI_GAP) / 2;
        ui_btn_surface(body, 0, y, hw, bh, "Options", on_detail_options, NULL);
        ui_btn_danger(body, hw + UI_GAP, y, hw, bh, "Delete file", on_detail_delete, NULL);
    }
}

/* ---- Options of one app: pinned, radios ---- */
void ui_render_app_options(void) {
    static const char *const k_radio[] = { "As set in Apps", "Allowed", "Blocked", "Blocked" };
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("App options", s_opt_back, true, &cw, &ch);
    const uint8_t f = rlp_rule_get(s_opt_name);
    const lv_coord_t bh = ui_btn_h();
    lv_coord_t y = 6;
    ui_value_row(body, 0, y, cw, bh, "Pin in My apps", (f & RLP_RULE_PIN) ? "On" : "Off", on_opt_pin, NULL);
    y += bh + UI_GAP;
    if (RLP_BOARD_TUNED && !(s_opt_file && s_sel_app.has_sig)) {
        ui_value_row(body, 0, y, cw, bh, "Wi-Fi", k_radio[rlp_rule_radio(f, RLP_RULE_WIFI)], on_opt_radio,
                     (void *)(uintptr_t)RLP_RULE_WIFI);
        y += bh + UI_GAP;
        ui_value_row(body, 0, y, cw, bh, "Bluetooth", k_radio[rlp_rule_radio(f, RLP_RULE_BT)], on_opt_radio,
                     (void *)(uintptr_t)RLP_RULE_BT);
        y += bh + UI_GAP;
    }
    if (s_opt_file && s_sel_app.has_data_fs && !s_sel_app.installed) {
        ui_btn_surface(body, 0, y, cw, bh, "Run without its data", on_detail_nodata, NULL);
    } else {
        ui_note(ui_label(body, 0, y, cw, UI_FONT_S, ui_pal().muted, "Radio: counts from the next install of this app."));
    }
}

/* =========================================================================
 * GET APPS (rlp_cat_*)
 * ========================================================================= */
static const char *order_word(rlp_cat_order_t o) {
#if RLP_HAS_APP_FIX
    if (o == RLP_CAT_PICKS) return "Picks";
#endif
    if (o == RLP_CAT_BY_NAME) return "Name";
    if (o == RLP_CAT_BY_DATE) return "New";
    return "Popular";
}

static void on_cat_order(lv_event_t *e) {
    (void)e;
#if RLP_HAS_APP_FIX
    s_cat_order = (rlp_cat_order_t)(((int)s_cat_order + 1) % 4);
    if (s_cat_order == RLP_CAT_PICKS && !RLP_BOARD_TUNED) s_cat_order = RLP_CAT_BY_DOWNLOADS;
#else
    s_cat_order = (rlp_cat_order_t)(((int)s_cat_order + 1) % 3);
#endif
    s_cat_api_pg = 1U;
    s_cat_sub_pg = 0U;
    load_cat_list_req();
    ui_open_view(RLP_VIEW_GET_APPS);
}

static void on_cat_search_open(lv_event_t *e) {
    (void)e;
    s_cat_searching = true;
    ui_open_view(RLP_VIEW_GET_APPS);
}

static void on_cat_search_cancel(lv_event_t *e) {
    (void)e;
    s_cat_searching = false;
    ui_open_view(RLP_VIEW_GET_APPS);
}

static void on_cat_search_go(lv_event_t *e) {
    (void)e;
    if (g_ta_a) snprintf(s_cat_query, sizeof(s_cat_query), "%s", lv_textarea_get_text(g_ta_a));
    s_cat_searching = false;
    s_cat_api_pg = 1U;
    s_cat_sub_pg = 0U;
    load_cat_list_req();
    ui_open_view(RLP_VIEW_GET_APPS);
}

static void on_cat_search_clear(lv_event_t *e) {
    (void)e;
    s_cat_query[0] = '\0';
    s_cat_searching = false;
    s_cat_api_pg = 1U;
    s_cat_sub_pg = 0U;
    load_cat_list_req();
    ui_open_view(RLP_VIEW_GET_APPS);
}

static void on_cat_prev(lv_event_t *e) {
    (void)e;
    if (s_cat_sub_pg > 0U) {
        s_cat_sub_pg--;
        load_cat_slice();
        ui_open_view(RLP_VIEW_GET_APPS);
    } else if (s_cat_api_pg > 1U) {
        uint8_t per = ui_per_page();
        s_cat_api_pg--;
        s_cat_sub_pg = (uint8_t)((RLP_CAT_PAGE_ITEMS - 1U) / per);
        load_cat_list_req();
        ui_open_view(RLP_VIEW_GET_APPS);
    }
}

static void on_cat_next(lv_event_t *e) {
    (void)e;
    uint8_t per = ui_per_page();
    uint32_t cur_end = (uint32_t)(s_cat_api_pg - 1U) * RLP_CAT_PAGE_ITEMS +
                       (uint32_t)(s_cat_sub_pg + 1U) * per;
    if (cur_end >= s_cat_total) return;
    if ((uint32_t)(s_cat_sub_pg + 1U) * per < RLP_CAT_PAGE_ITEMS) {
        s_cat_sub_pg++;
        load_cat_slice();
        ui_open_view(RLP_VIEW_GET_APPS);
    } else {
        s_cat_api_pg++;
        s_cat_sub_pg = 0U;
        load_cat_list_req();
        ui_open_view(RLP_VIEW_GET_APPS);
    }
}

static void on_cat_retry(lv_event_t *e) {
    (void)e;
    load_cat_list_req();
    ui_open_view(RLP_VIEW_GET_APPS);
}

static void on_cat_open_detail(lv_event_t *e) {
    size_t idx = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= s_cat_page_cnt) return;
    s_sel_cat = s_cat_page[idx];
    s_ver_back = RLP_VIEW_GET_APPS;
    ui_open_view(RLP_VIEW_GET_APP_DETAIL);
}

void ui_render_get_apps(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Get apps", RLP_VIEW_HOME, true, &cw, &ch);
    lv_coord_t bh = ui_btn_h();

    if (!rlp_net_is_connected()) {
        ui_empty_state(body, 12, cw, ch - 24,
                       "Wi-Fi is off. Connect to browse online apps.",
                       "Connect Wi-Fi", ui_on_nav, (void *)(uintptr_t)RLP_VIEW_WIFI);
        return;
    }

    if (s_cat_searching) {
        lv_coord_t bw = 72;
        lv_coord_t iw = cw - bw - UI_GAP - (s_cat_query[0] ? 60 + UI_GAP : 0);
        g_ta_a = ui_input(body, 0, 14, iw, bh, "Search apps", s_cat_query, false);
        if (s_cat_query[0]) ui_btn_surface(body, iw + UI_GAP, 14, 60, bh, "Clear", on_cat_search_clear, NULL);
        ui_btn_accent(body, cw - bw, 14, bw, bh, "Search", on_cat_search_go, NULL);
        ui_btn_surface(body, 0, 14 + bh + UI_GAP, cw, ui_is_big() ? 32 : 28, "Find other files on GitHub", ui_on_nav, (void *)(uintptr_t)RLP_VIEW_FIND);
        g_kb = ui_attach_kb(false, on_cat_search_go, on_cat_search_cancel);
        lv_keyboard_set_textarea(g_kb, g_ta_a);
        return;
    }

    char msg[48];
    rlp_cat_state_t st = rlp_cat_state(msg, sizeof(msg));
    uint8_t per = ui_per_page();
    uint32_t total_pages = s_cat_total > 0U ? (((uint32_t)s_cat_total + per - 1U) / per) : 1U;
    uint32_t cur_page = ((uint32_t)(s_cat_api_pg - 1U) * RLP_CAT_PAGE_ITEMS) / per + s_cat_sub_pg;

    /* Required single notice line on list */
    const char *note_txt = ui_is_tall() ? "LauncherHub, not checked" : "From LauncherHub, not checked";
#if RLP_HAS_APP_FIX
    if (s_cat_order == RLP_CAT_PICKS) note_txt = "For this board, not checked";
#endif
    lv_obj_t *note = ui_label(body, 0, 0, cw - 42, UI_FONT_S, p.muted, note_txt);
    ui_one_line(note, UI_FONT_S);
    char pgbuf[24];
    snprintf(pgbuf, sizeof(pgbuf), "%u/%u", (unsigned)(cur_page + 1U), (unsigned)total_pages);
    lv_obj_t *pgl = ui_label(body, cw - 40, 0, 40, UI_FONT_S, p.muted, pgbuf);
    lv_obj_set_style_text_align(pgl, LV_TEXT_ALIGN_RIGHT, 0);

    lv_coord_t nav_y = ch - bh - 6;
    lv_coord_t list_h = nav_y - 22;

    if (st == RLP_CAT_LOADING || st == RLP_CAT_IDLE) {
        ui_empty_state(body, 16, cw, list_h, "Loading...", NULL, NULL, NULL);
    } else if (st == RLP_CAT_FAILED) {
        ui_empty_state(body, 16, cw, list_h,
                       msg[0] ? msg : "Could not load app list. Check Wi-Fi and try again.",
                       "Retry", on_cat_retry, NULL);
    } else if (s_cat_page_cnt == 0U) {
        ui_empty_state(body, 16, cw, list_h,
                       s_cat_query[0] ? "No apps match your search." : "No apps found.",
                       s_cat_query[0] ? "Clear search" : "Retry",
                       s_cat_query[0] ? on_cat_search_clear : on_cat_retry, NULL);
    } else {
        lv_coord_t rh = ui_is_big() ? 48 : 40;
        for (size_t i = 0; i < s_cat_page_cnt; ++i) {
            ui_row_t r;
            memset(&r, 0, sizeof(r));
            snprintf(r.title, sizeof(r.title), "%.39s", s_cat_page[i].name);
            const char *about = rlp_cat_about(s_cat_page[i].fid);
            snprintf(r.sub, sizeof(r.sub), "%.*s", (int)sizeof(r.sub) - 1,
                     about ? about : s_cat_page[i].author[0] ? s_cat_page[i].author : "Unknown");
            r.has_letter = true;
            r.letter = r.title[0] ? r.title[0] : 'A';
            r.letter_bg = ui_letter_color(r.title);
            ui_row_btn(body, 0, 16 + (lv_coord_t)i * (rh + UI_GAP), cw, rh,
                       &r, on_cat_open_detail, (void *)(uintptr_t)i);
        }
    }

    /* Bottom bar: Prev | Order | Next | Search */
    const bool tall = ui_is_tall();
    lv_coord_t pw = tall ? 42 : 56, nw = pw, ow = tall ? 64 : 92, sw = cw - pw - nw - ow - 3 * UI_GAP;
    lv_obj_t *pb = ui_btn_surface(body, 0, nav_y, pw, bh, "Prev", on_cat_prev, NULL);
    if (cur_page == 0U) ui_disable_btn(pb);
    ui_btn_surface(body, pw + UI_GAP, nav_y, ow, bh, order_word(s_cat_order), on_cat_order, NULL);
    lv_obj_t *nb = ui_btn_surface(body, pw + ow + 2 * UI_GAP, nav_y, nw, bh, "Next", on_cat_next, NULL);
    if (cur_page + 1U >= total_pages) ui_disable_btn(nb);
    ui_btn_accent(body, cw - sw, nav_y, sw, bh, s_cat_query[0] ? "Filter*" : "Search",
                  on_cat_search_open, NULL);
}

static const char *ver_fit_word(const rlp_cat_version_t *v, bool *out_no_data, bool *out_too_big) {
    uint32_t max_b = rlp_wide_max_bytes();
    uint32_t app_b = v->app_size ? v->app_size : v->file_size;
    *out_no_data = false;
    *out_too_big = false;
    if (app_b == 0U) return "Fits";
    if (app_b > max_b) {
        *out_too_big = true;
        return "Too big for this board";
    }
    if (v->data_size > 0U && app_b + v->data_size > max_b) {
        *out_no_data = true;
        return "Installs without data: may not save settings";
    }
    if (app_b + v->data_size > RLP_SPACE_SIZE) return "Fits. Uses the SD card, starts slower";
    return "Fits";
}

static void on_ver_step(lv_event_t *e) {
    if (s_ver_total < 2U) return;
    s_ver_pg = (uint8_t)((s_ver_pg + (size_t)(uintptr_t)lv_event_get_user_data(e)) % s_ver_total);
    load_ver_slice();
    ui_open_view(RLP_VIEW_GET_APP_DETAIL);
}

static void set_origin(rlp_inst_origin_t *o, const char *fid, const rlp_cat_version_t *v) {
    memset(o, 0, sizeof(*o));
    snprintf(o->fid, sizeof(o->fid), "%.39s", fid ? fid : "");
    snprintf(o->version, sizeof(o->version), "%.23s", v->version);
    snprintf(o->date, sizeof(o->date), "%.10s", v->date);
}

static void start_listed_install(const char *fid, const char *name, const rlp_cat_version_t *v) {
    bool no_data = false, too_big = false;
    ver_fit_word(v, &no_data, &too_big);
    if (too_big) {
        ui_show_toast("Too big for app space");
        return;
    }
    rlp_inst_origin_t from;
    set_origin(&from, fid, v);
    esp_err_t err = rlp_inst_start_listed(
        v->url, name,
        (uint8_t)(RLP_INST_F_START | (no_data ? RLP_INST_F_NO_DATA : 0U)),
        &from);
    if (err == ESP_OK) ui_open_view(RLP_VIEW_INSTALL);
    else ui_show_toast(err == ESP_ERR_INVALID_STATE ? "Busy: job running" : "Install refused");
}

static void on_cat_install(lv_event_t *e) {
    (void)e;
    if (s_ver_sel >= s_ver_cnt) return;
    start_listed_install(s_sel_cat.fid, s_sel_cat.name, &s_ver_page[s_ver_sel]);
}

static void on_cat_save_sd(lv_event_t *e) {
    (void)e;
    if (s_ver_sel >= s_ver_cnt) return;
    const rlp_cat_version_t *v = &s_ver_page[s_ver_sel];
    rlp_inst_origin_t from;
    set_origin(&from, s_sel_cat.fid, v);
    esp_err_t err = rlp_dl_add(v->url, s_sel_cat.name, &from);
    ui_show_toast(err == ESP_OK ? "Downloading in the background"
                  : err == ESP_ERR_INVALID_STATE ? "Already on its way"
                  : err == ESP_ERR_NOT_FOUND ? "No SD card found"
                  : err == ESP_ERR_NO_MEM ? "The download list is full" : "Download refused");
    ui_update_hdr_wifi();
}

void ui_render_get_app_detail(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame(s_sel_cat.name, s_ver_back, true, &cw, &ch);
    char msg[48];
    rlp_cat_state_t st = rlp_cat_state(msg, sizeof(msg));

    if (st == RLP_CAT_LOADING || st == RLP_CAT_IDLE) {
        ui_empty_state(body, 12, cw, ch - 24, "Loading versions...", NULL, NULL, NULL);
        return;
    }
    if (st == RLP_CAT_FAILED || s_ver_cnt == 0U) {
        ui_empty_state(body, 12, cw, ch - 24,
                       msg[0] ? msg : "No versions found for this app.",
                       "Back", ui_on_nav, (void *)(uintptr_t)s_ver_back);
        return;
    }

    lv_coord_t bh = ui_btn_h();
    const char *about = rlp_cat_about(s_sel_cat.fid);
    lv_obj_t *al = ui_label(body, 0, 0, cw, UI_FONT_S, p.text, about ? about : "No description yet.");
    lv_label_set_long_mode(al, LV_LABEL_LONG_DOT);
    const lv_coord_t al_h = (ui_is_tall() ? 3 : 2) * lv_font_get_line_height(UI_FONT_S) + 2;
    lv_obj_set_height(al, al_h);
    lv_coord_t y = al_h + 2;
    char by[40] = "";
    if (s_sel_cat.author[0]) snprintf(by, sizeof(by), "by %.23s", s_sel_cat.author);
    lv_obj_t *bl = ui_label(body, 0, y, cw, UI_FONT_S, p.muted, by);
    ui_one_line(bl, UI_FONT_S);
    y += lv_font_get_line_height(UI_FONT_S) + 4;
    rlp_inst_origin_t org;
    bool have_org = rlp_inst_app_origin(&org);
    /* The arrows change the version: beside it, or upright below it. */
    const bool tall = ui_is_tall();
    const bool many = s_ver_total > 1U;
    const lv_coord_t aw = tall ? 56 : 40;
    const lv_coord_t vx = many && !tall ? aw + UI_GAP : 0;
    for (size_t i = 0; i < s_ver_cnt; ++i) {
        const rlp_cat_version_t *v = &s_ver_page[i];
        bool no_data = false, too_big = false;
        ver_fit_word(v, &no_data, &too_big);
        bool is_inst = have_org &&
                       strcmp(org.fid, s_sel_cat.fid) == 0 &&
                       strcmp(org.version, v->version) == 0 &&
                       strcmp(org.date, v->date) == 0;
        ui_row_t r;
        memset(&r, 0, sizeof(r));
        const char *vn = v->version[0] ? v->version : "Version";
        if (many && !tall) {
            snprintf(r.title, sizeof(r.title), "%.23s  (%u/%u)", vn, (unsigned)(s_ver_pg + 1U), (unsigned)s_ver_total);
        } else {
            snprintf(r.title, sizeof(r.title), "%.23s", vn);
        }
        if (v->file_size > 0U) {
            char sz[16];
            fmt_bytes(sz, sizeof(sz), v->file_size);
            if (v->date[0]) snprintf(r.sub, sizeof(r.sub), "%s  %s", sz, v->date);
            else snprintf(r.sub, sizeof(r.sub), "%s", sz);
        } else {
            snprintf(r.sub, sizeof(r.sub), "%s", v->date);
        }
        snprintf(r.tag, sizeof(r.tag), "%s", is_inst ? "Installed" : too_big ? "Too big" : v->file_size ? "Fits" : "");
        r.accent_tag = is_inst || !too_big;
        r.danger_tag = !is_inst && too_big;
        ui_row_btn(body, vx, y, cw - 2 * vx, bh, &r, ui_on_nav, (void *)(uintptr_t)RLP_VIEW_GET_APP_INFO);
        if (tall) y += bh + UI_GAP;
        if (many) {
            ui_btn_surface(body, 0, y, aw, bh, LV_SYMBOL_LEFT, on_ver_step, (void *)(uintptr_t)(s_ver_total - 1U));
            ui_btn_surface(body, cw - aw, y, aw, bh, LV_SYMBOL_RIGHT, on_ver_step, (void *)(uintptr_t)1U);
            if (tall) {
                char pos[24];
                snprintf(pos, sizeof(pos), "Version %u/%u", (unsigned)(s_ver_pg + 1U), (unsigned)s_ver_total);
                lv_obj_t *pl = ui_label(body, aw, y + (bh - 15) / 2, cw - 2 * aw, UI_FONT_S, p.muted, pos);
                lv_obj_set_style_text_align(pl, LV_TEXT_ALIGN_CENTER, 0);
            }
        }
        if (many || !tall) y += bh + UI_GAP;
    }

    const rlp_cat_version_t *sel = &s_ver_page[s_ver_sel];
    bool no_data = false, too_big = false;
    const char *fit = ver_fit_word(sel, &no_data, &too_big);
    rlp_cat_board_t board = rlp_cat_direct_url(s_sel_cat.fid) ? RLP_CAT_BOARD_THIS : rlp_cat_board_of(sel->url);
    char note[72];
    snprintf(note, sizeof(note), "%s", too_big ? fit
             : no_data ? fit
             : board == RLP_CAT_BOARD_THIS ? "Made for this board"
             : board == RLP_CAT_BOARD_OTHER ? "For another board: touch may not work" : fit);
    lv_obj_t *fl = ui_label(body, 0, y, cw, UI_FONT_S,
                            too_big || board == RLP_CAT_BOARD_OTHER ? p.text : p.muted, note);
    ui_note(fl);

    lv_coord_t act_y = ch - bh - 4;
    const lv_coord_t bw = (cw - 2 * UI_GAP) / 3 + (tall ? 0 : 12);
    lv_obj_t *ib = ui_btn_accent(body, 0, act_y, bw, bh, "Install", on_cat_install, NULL);
    if (too_big) ui_disable_btn(ib);
    ui_btn_surface(body, bw + UI_GAP, act_y, cw - (bw + UI_GAP) - 52 - UI_GAP, bh,
                   "Download", on_cat_save_sd, NULL);
    ui_btn_surface(body, cw - 52, act_y, 52, bh, "More", ui_on_nav, (void *)(uintptr_t)RLP_VIEW_GET_APP_INFO);
}

/* Everything known about the app and the chosen version. */
void ui_render_get_app_info(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("App info", RLP_VIEW_GET_APP_DETAIL, true, &cw, &ch);
    if (s_ver_sel >= s_ver_cnt) {
        ui_empty_state(body, 12, cw, ch - 24, "No version chosen.", "Back", ui_on_nav,
                       (void *)(uintptr_t)RLP_VIEW_GET_APP_DETAIL);
        return;
    }
    const rlp_cat_version_t *v = &s_ver_page[s_ver_sel];
    const char *about = rlp_cat_about(s_sel_cat.fid);
    const char *project = rlp_cat_project(s_sel_cat.fid);
    const char *file = strrchr(v->url, '/');
    char size[16] = "Not known", data[32] = "";
    if (v->file_size > 0U) fmt_bytes(size, sizeof(size), v->file_size);
    if (v->data_size > 0U) {
        char d[16];
        fmt_bytes(d, sizeof(d), v->data_size);
        snprintf(data, sizeof(data), ", data %s", d);
    }
    lv_obj_t *card = ui_panel(body, 0, 6, cw, ch - 12, &p);
    lv_obj_add_flag(card, LV_OBJ_FLAG_SCROLLABLE); /* Long texts on the small screen */
    lv_obj_set_scroll_dir(card, LV_DIR_VER);
    lv_obj_t *l = ui_label(card, 0, 0, cw - 20, UI_FONT_S, p.text, "");
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    ui_set_san_fmt(l, "%.39s\n%.160s\n\nAuthor: %.23s\nVersion: %.23s\nDate: %.10s\nSize: %s%s\nFile: %.80s\nProject: %.80s",
                   s_sel_cat.name, about ? about : "No description yet.",
                   s_sel_cat.author[0] ? s_sel_cat.author : "Not known",
                   v->version[0] ? v->version : "Not known", v->date[0] ? v->date : "Not known",
                   size, data, file ? file + 1 : v->url, project ? project : "Not known");
}

/* =========================================================================
 * MANAGE APP (RLP_VIEW_APP_MANAGE)
 * ========================================================================= */
static void on_manage_update(lv_event_t *e) {
    (void)e;
    if (s_mgr_fid[0] == '\0') return;
    if (rlp_cat_state(NULL, 0) == RLP_CAT_READY) {
        rlp_cat_version_t best;
        if (find_newest_version(&best, NULL, NULL, true)) {
            rlp_inst_origin_t org;
            bool has_org = rlp_inst_app_origin(&org) && org.fid[0] != '\0';
            bool is_latest = (best.date[0] == '\0' && strcmp(best.version, "latest") == 0);
            if (!has_org || is_latest || rlp_cat_is_newer(org.date, best.date)) {
                /* The exact name: the app's settings are kept for it. */
                char name[RLP_INST_NAME_MAX + 1U];
                if (rlp_inst_app_name(name, sizeof(name))) start_listed_install(s_mgr_fid, name, &best);
                return;
            }
        }
    }
    if (!rlp_net_is_connected()) {
        ui_show_toast("Connect Wi-Fi first");
        return;
    }
    s_cat_prev_st = RLP_CAT_LOADING;
    rlp_cat_load_versions(s_mgr_fid);
    ui_open_view(RLP_VIEW_APP_MANAGE);
}

static void on_manage_versions(lv_event_t *e) {
    (void)e;
    char name[RLP_INST_NAME_MAX + 1U];
    if (s_mgr_fid[0] == '\0' || !rlp_inst_app_name(name, sizeof(name))) return;
    memset(&s_sel_cat, 0, sizeof(s_sel_cat));
    snprintf(s_sel_cat.fid, sizeof(s_sel_cat.fid), "%.39s", s_mgr_fid);
    snprintf(s_sel_cat.name, sizeof(s_sel_cat.name), "%.39s", name);
    s_ver_back = RLP_VIEW_APP_MANAGE;
    ui_open_view(RLP_VIEW_GET_APP_DETAIL);
}

static void on_manage_remove(lv_event_t *e) {
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again",
                        "Removes app and its settings")) return;
    esp_err_t err = rlp_inst_remove_app();
    if (err == ESP_OK) {
        memset(&s_app_upd, 0, sizeof(s_app_upd));
        s_apps_dirty = true;
        ui_show_toast("App removed");
        ui_open_view(RLP_VIEW_HOME);
    } else {
        ui_show_toast("Could not remove app");
        g_refresh_view = true;
    }
}

void ui_render_app_manage(void) {
    ui_palette_t p = ui_pal();
    bool has_app = ui_get_installed_app_display(g_ui_app_name, sizeof(g_ui_app_name));
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame(has_app ? g_ui_app_name : "Manage app", RLP_VIEW_HOME, true, &cw, &ch);
    lv_coord_t bh = ui_btn_h();
    lv_coord_t hw = (cw - UI_GAP) / 2;

    rlp_inst_origin_t org;
    bool has_org = rlp_inst_app_origin(&org) && org.fid[0] != '\0';
    char line1[72];
    if (has_org) {
        if (org.date[0]) {
            snprintf(line1, sizeof(line1), "Version %.23s of %.10s",
                     org.version, org.date);
        } else {
            snprintf(line1, sizeof(line1), "Version %.23s", org.version);
        }
    } else {
        snprintf(line1, sizeof(line1), "Version not known");
    }
    const uint8_t radio = has_app ? rlp_inst_app_radio() : 0U;
    if (radio != 0U) {
        const size_t at = strlen(line1);
        const bool off = radio >= RLP_INST_RADIO_NO_WIFI;
        const uint8_t which = off ? radio >> 2 : radio;
        snprintf(line1 + at, sizeof(line1) - at, "  |  %s%s", which == 3U ? "Wi-Fi, BT" : which == 1U ? "Wi-Fi" : "Bluetooth",
                 off ? " blocked" : "");
    }
    ui_one_line(ui_label(body, 0, 6, cw, UI_FONT_S, p.muted, line1),
                UI_FONT_S);

    bool in_list = (s_mgr_fid[0] != '\0');
    bool online = rlp_net_is_connected();
    rlp_cat_state_t st = rlp_cat_state(NULL, 0);
    bool checking = in_list && online && (st == RLP_CAT_LOADING);

    char line2[72];
    uint32_t line2_col = p.muted;
    const char *upd_lbl = NULL; /* Set: a version to install is known */

    if (!in_list) {
        snprintf(line2, sizeof(line2), "Not from the app list: no update check");
    } else if (!online && st != RLP_CAT_READY) {
        snprintf(line2, sizeof(line2), "Offline: no update check");
    } else if (checking) {
        snprintf(line2, sizeof(line2), "Checking for updates...");
    } else if (st == RLP_CAT_FAILED) {
        snprintf(line2, sizeof(line2), "Update check failed");
    } else if (st == RLP_CAT_READY) {
        rlp_cat_version_t best;
        if (find_newest_version(&best, NULL, NULL, true)) {
            if (has_org) {
                if (rlp_cat_is_newer(org.date, best.date)) {
                    snprintf(line2, sizeof(line2), "Version %.23s is ready (%.10s)",
                             best.version, best.date);
                    line2_col = p.accent;
                    upd_lbl = "Update";
                    snprintf(s_app_upd.fid, sizeof(s_app_upd.fid), "%.39s", org.fid);
                    snprintf(s_app_upd.version, sizeof(s_app_upd.version), "%.23s", best.version);
                    snprintf(s_app_upd.date, sizeof(s_app_upd.date), "%.10s", best.date);
                    s_app_upd.available = true;
                } else if (best.date[0] == '\0' && strcmp(best.version, "latest") == 0) {
                    snprintf(line2, sizeof(line2), "No version date: cannot check");
                    upd_lbl = "Reinstall";
                    if (strcmp(s_app_upd.fid, org.fid) == 0) {
                        memset(&s_app_upd, 0, sizeof(s_app_upd));
                    }
                } else {
                    snprintf(line2, sizeof(line2), "Up to date");
                    if (strcmp(s_app_upd.fid, org.fid) == 0) {
                        memset(&s_app_upd, 0, sizeof(s_app_upd));
                    }
                }
            } else {
                if (best.date[0]) {
                    snprintf(line2, sizeof(line2), "Newest: %.23s (%.10s)",
                             best.version, best.date);
                } else {
                    snprintf(line2, sizeof(line2), "Latest release available");
                }
                line2_col = p.accent;
                upd_lbl = "Install newest";
            }
        } else if (find_newest_version(&best, NULL, NULL, false)) {
            snprintf(line2, sizeof(line2), "Version %.23s is too big", best.version);
        } else {
            snprintf(line2, sizeof(line2), "Update check failed");
        }
    } else {
        snprintf(line2, sizeof(line2), "Update check failed");
    }

    ui_note(ui_label(body, 0, 24, cw, UI_FONT_S, line2_col, line2));

    lv_coord_t y = ui_is_tall() ? 60 : 46;
    ui_btn_accent(body, 0, y, hw, bh, LV_SYMBOL_PLAY " Start", on_home_start, NULL);
    lv_obj_t *ub = upd_lbl
        ? (strcmp(upd_lbl, "Reinstall") == 0
               ? ui_btn_surface(body, hw + UI_GAP, y, hw, bh, upd_lbl, on_manage_update, NULL)
               : ui_btn_accent(body, hw + UI_GAP, y, hw, bh, upd_lbl, on_manage_update, NULL))
        : ui_btn_surface(body, hw + UI_GAP, y, hw, bh, "Check again", on_manage_update, NULL);
    if (!in_list || checking) ui_disable_btn(ub);

    y += bh + UI_GAP;
    lv_obj_t *vb = ui_btn_surface(body, 0, y, hw, bh, "Versions", on_manage_versions, NULL);
    if (!in_list) ui_disable_btn(vb);
    ui_btn_surface(body, hw + UI_GAP, y, hw, bh, "App data", ui_on_nav,
                   (void *)(uintptr_t)RLP_VIEW_APP_SPACE);

    y += bh + UI_GAP;
    ui_btn_surface(body, 0, y, hw, bh, "Options", on_manage_options, NULL);
    ui_btn_danger(body, hw + UI_GAP, y, hw, bh, "Remove", on_manage_remove, NULL);
}

/* =========================================================================
 * FILES (rlp_fm_*)
 * ========================================================================= */
static void on_fm_prev(lv_event_t *e) {
    (void)e;
    if (s_fm_pg > 0U) s_fm_pg--;
    ui_open_view(RLP_VIEW_FILES);
}

static void on_fm_next(lv_event_t *e) {
    (void)e;
    uint8_t per = ui_per_page();
    uint16_t n_pages = s_fm_total > 0U ? (uint16_t)((s_fm_total + per - 1U) / per) : 1U;
    if (s_fm_pg + 1U < n_pages) s_fm_pg++;
    ui_open_view(RLP_VIEW_FILES);
}

static void on_fm_up(lv_event_t *e) {
    (void)e;
    if (strcmp(s_fm_dir, "/sdcard") == 0) return;
    char *slash = strrchr(s_fm_dir, '/');
    if (!slash || slash <= s_fm_dir + 7) snprintf(s_fm_dir, sizeof(s_fm_dir), "/sdcard");
    else *slash = '\0';
    s_fm_pg = 0;
    ui_open_view(RLP_VIEW_FILES);
}

static void on_fm_mkdir_open(lv_event_t *e) {
    (void)e;
    s_fm_mkdir_open = true;
    ui_open_view(RLP_VIEW_FILES);
}

static void on_fm_mkdir_cancel(lv_event_t *e) {
    (void)e;
    s_fm_mkdir_open = false;
    ui_open_view(RLP_VIEW_FILES);
}

static void on_fm_mkdir_save(lv_event_t *e) {
    (void)e;
    if (!g_ta_a) return;
    const char *name = lv_textarea_get_text(g_ta_a);
    char full[RLP_FM_PATH_MAX + 1U];
    if (!name || !name[0] || !join_path(full, sizeof(full), s_fm_dir, name)) {
        ui_show_toast("Enter a folder name");
        return;
    }
    esp_err_t err = rlp_fm_mkdir(full);
    s_fm_mkdir_open = false;
    ui_show_toast(err == ESP_OK ? "Folder created" : "Could not create folder");
    ui_open_view(RLP_VIEW_FILES);
}

static void on_fm_row(lv_event_t *e) {
    size_t idx = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= s_fm_page_cnt) return;
    const rlp_fm_entry_t *ent = &s_fm_page[idx];
    if (ent->is_dir) {
        char next[RLP_FM_PATH_MAX + 1U];
        if (join_path(next, sizeof(next), s_fm_dir, ent->name) && rlp_fm_path_ok(next)) {
            snprintf(s_fm_dir, sizeof(s_fm_dir), "%s", next);
            s_fm_pg = 0;
            ui_open_view(RLP_VIEW_FILES);
        } else {
            ui_show_toast("Path too long");
        }
    } else {
        s_sel_file = *ent;
        s_fm_ren_open = false;
        ui_open_view(RLP_VIEW_FILE_SHEET);
    }
}

static void on_fm_folder_sheet(lv_event_t *e) {
    size_t idx = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= s_fm_page_cnt) return;
    s_sel_file = s_fm_page[idx];
    s_fm_ren_open = false;
    ui_open_view(RLP_VIEW_FILE_SHEET);
}

static void on_fm_paste(lv_event_t *e) {
    (void)e;
    if (!s_clip_active) return;
    esp_err_t err = rlp_fm_start_copy(s_clip_path, s_fm_dir, s_clip_move);
    if (err == ESP_OK) {
        s_clip_active = false;
        ui_show_toast(s_clip_move ? "Moving..." : "Copying...");
    } else {
        ui_show_toast("Could not start paste");
    }
    ui_open_view(RLP_VIEW_FILES);
}

static void on_fm_clip_cancel(lv_event_t *e) {
    (void)e;
    s_clip_active = false;
    ui_open_view(RLP_VIEW_FILES);
}

static void on_fm_job_cancel(lv_event_t *e) {
    (void)e;
    rlp_fm_cancel();
    ui_show_toast("Cancelling...");
}

void ui_render_files(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Files", RLP_VIEW_HOME, true, &cw, &ch);
    lv_coord_t bh = ui_btn_h();

    rlp_fm_status_t fms;
    rlp_fm_get_status(&fms);
    if (fms.busy) {
        ui_progress_card(body, cw, ch - 8, "Files", fms.msg, fms.pct, 0, 0,
                         NULL, "Cancel", on_fm_job_cancel, true);
        return;
    }

    if (s_fm_mkdir_open) {
        lv_coord_t bw = 68;
        lv_coord_t iw = cw - 2 * (bw + UI_GAP);
        g_ta_a = ui_input(body, 0, 14, iw, bh, ui_is_tall() ? "Name" : "Folder name", "", false);
        ui_btn_surface(body, iw + UI_GAP, 14, bw, bh, "Cancel", on_fm_mkdir_cancel, NULL);
        ui_btn_accent(body, cw - bw, 14, bw, bh, "Create", on_fm_mkdir_save, NULL);
        g_kb = ui_attach_kb(false, on_fm_mkdir_save, on_fm_mkdir_cancel);
        lv_keyboard_set_textarea(g_kb, g_ta_a);
        return;
    }

    const rlp_storage_info_t *st = rlp_storage_get_info();
    lv_obj_t *pl = ui_label(body, 0, 0, cw, UI_FONT_S, p.muted, s_fm_dir);
    ui_one_line(pl, UI_FONT_S);

    lv_coord_t nav_y = ch - bh - 6;
    uint8_t per = ui_per_page();
    uint16_t n_pages = s_fm_total > 0U ? (uint16_t)((s_fm_total + per - 1U) / per) : 1U;

    if (!st->sd_ok) {
        ui_empty_state(body, 16, cw, nav_y - 22,
                       "No SD card found. Insert a card to browse files.",
                       "My apps", ui_on_nav, (void *)(uintptr_t)RLP_VIEW_APPS);
    } else if (s_fm_page_cnt == 0U) {
        ui_empty_state(body, 16, cw, nav_y - 22, "This folder is empty.",
                       "New folder", on_fm_mkdir_open, NULL);
    } else {
        lv_coord_t rh = ui_is_big() ? 48 : 40;
        for (size_t i = 0; i < s_fm_page_cnt; ++i) {
            const rlp_fm_entry_t *ent = &s_fm_page[i];
            ui_row_t r;
            memset(&r, 0, sizeof(r));
            snprintf(r.title, sizeof(r.title), "%.39s", ent->name);
            if (ent->is_dir) {
                snprintf(r.sub, sizeof(r.sub), "Folder");
            } else {
                fmt_bytes(r.sub, sizeof(r.sub), ent->size);
                if (is_bin_name(ent->name)) {
                    snprintf(r.tag, sizeof(r.tag), "App");
                    r.accent_tag = true;
                }
            }
            lv_coord_t more_w = ent->is_dir ? 60 : 0; /* A folder opens on tap: its actions need a button */
            lv_coord_t ry = 16 + (lv_coord_t)i * (rh + UI_GAP);
            ui_row_btn(body, 0, ry, cw - (more_w ? more_w + UI_GAP : 0), rh,
                       &r, on_fm_row, (void *)(uintptr_t)i);
            if (more_w) {
                ui_btn_surface(body, cw - more_w, ry, more_w, rh, "Edit",
                               on_fm_folder_sheet, (void *)(uintptr_t)i);
            }
        }
    }

    if (s_clip_active) {
        /* The target folder can be anywhere: keep moving around possible. */
        const bool tall = ui_is_tall();
        lv_coord_t uw = tall ? 30 : 42, sw = tall ? 42 : 50, xw = tall ? 30 : 62, vw = cw - uw - 2 * sw - xw - 4 * UI_GAP;
        lv_obj_t *ub = ui_btn_surface(body, 0, nav_y, uw, bh, "Up", on_fm_up, NULL);
        if (strcmp(s_fm_dir, "/sdcard") == 0) ui_disable_btn(ub);
        lv_obj_t *pb = ui_btn_surface(body, uw + UI_GAP, nav_y, sw, bh, "Prev", on_fm_prev, NULL);
        if (s_fm_pg == 0U) ui_disable_btn(pb);
        lv_obj_t *nb = ui_btn_surface(body, uw + sw + 2 * UI_GAP, nav_y, sw, bh, "Next", on_fm_next, NULL);
        if (s_fm_pg + 1U >= n_pages) ui_disable_btn(nb);
        ui_btn_surface(body, cw - vw - UI_GAP - xw, nav_y, xw, bh, tall ? LV_SYMBOL_CLOSE : "Cancel", on_fm_clip_cancel, NULL);
        ui_btn_accent(body, cw - vw, nav_y, vw, bh, "Paste", on_fm_paste, NULL);
    } else {
        const bool tall = ui_is_tall();
        lv_coord_t uw = tall ? 36 : 46, pw = tall ? 42 : 54, nw = pw, gw = tall ? 26 : 38, fw = cw - uw - pw - nw - gw - 4 * UI_GAP;
        lv_obj_t *ub = ui_btn_surface(body, 0, nav_y, uw, bh, "Up", on_fm_up, NULL);
        if (strcmp(s_fm_dir, "/sdcard") == 0) ui_disable_btn(ub);
        lv_obj_t *pb = ui_btn_surface(body, uw + UI_GAP, nav_y, pw, bh, "Prev", on_fm_prev, NULL);
        if (s_fm_pg == 0U) ui_disable_btn(pb);
        char pbuf[16];
        snprintf(pbuf, sizeof(pbuf), "%u/%u", (unsigned)(s_fm_pg + 1U), (unsigned)n_pages);
        lv_obj_t *pg = ui_label(body, uw + pw + 2 * UI_GAP, nav_y + (bh - 14) / 2, gw,
                                UI_FONT_S, p.muted, pbuf);
        lv_obj_set_style_text_align(pg, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t *nb = ui_btn_surface(body, uw + pw + gw + 3 * UI_GAP, nav_y, nw, bh, "Next", on_fm_next, NULL);
        if (s_fm_pg + 1U >= n_pages) ui_disable_btn(nb);
        ui_btn_accent(body, cw - fw, nav_y, fw, bh, tall ? "+ " LV_SYMBOL_DIRECTORY : "+Folder", on_fm_mkdir_open, NULL);
    }
}

static void on_fs_install(lv_event_t *e) {
    (void)e;
    char full[RLP_FM_PATH_MAX + 1U];
    if (!join_path(full, sizeof(full), s_fm_dir, s_sel_file.name)) {
        ui_show_toast("Path too long");
        return;
    }
    esp_err_t err = rlp_inst_start_sd(full, RLP_INST_F_START);
    if (err == ESP_OK) ui_open_view(RLP_VIEW_INSTALL);
    else ui_show_toast(err == ESP_ERR_INVALID_STATE ? "Busy: job running" : "Install refused");
}

static void on_fs_seal(lv_event_t *e) {
    (void)e;
    char full[RLP_FM_PATH_MAX + 1U];
    if (!join_path(full, sizeof(full), s_fm_dir, s_sel_file.name)) {
        ui_show_toast("Path too long");
        return;
    }
    if (!rlp_vault_on() || rlp_vault_locked()) {
        ui_show_toast(rlp_vault_on() ? "Open the vault first" : "Turn on the vault first");
        ui_open_view(RLP_VIEW_VAULT);
        return;
    }
    const esp_err_t err = rlp_cf_is_name(full) ? rlp_fm_start_unseal(full) : rlp_fm_start_seal(full);
    if (err == ESP_OK) {
        ui_open_view(RLP_VIEW_FILES);
    } else if (err == ESP_ERR_NOT_FOUND) {
        ui_show_toast(rlp_cf_is_name(full) ? "Enter the code of its key" : "Write the code down, then encrypt");
        ui_vault_file_key();
    } else {
        ui_show_toast(err == ESP_ERR_INVALID_SIZE ? "Name too long" : err == ESP_ERR_INVALID_CRC ? "Key damaged: enter its code"
                      : err == ESP_ERR_INVALID_STATE ? "Busy: job running" : "Could not start");
    }
}

static void on_fs_copy(lv_event_t *e) {
    (void)e;
    if (!join_path(s_clip_path, sizeof(s_clip_path), s_fm_dir, s_sel_file.name)) {
        ui_show_toast("Path too long");
        return;
    }
    s_clip_active = true;
    s_clip_move = false;
    ui_show_toast("Open target folder, tap Paste");
    ui_open_view(RLP_VIEW_FILES);
}

static void on_fs_move(lv_event_t *e) {
    (void)e;
    if (!join_path(s_clip_path, sizeof(s_clip_path), s_fm_dir, s_sel_file.name)) {
        ui_show_toast("Path too long");
        return;
    }
    s_clip_active = true;
    s_clip_move = true;
    ui_show_toast("Open target folder, tap Paste");
    ui_open_view(RLP_VIEW_FILES);
}

static void on_fs_ren_open(lv_event_t *e) {
    (void)e;
    s_fm_ren_open = true;
    ui_open_view(RLP_VIEW_FILE_SHEET);
}

static void on_fs_ren_save(lv_event_t *e) {
    (void)e;
    if (!g_ta_a) return;
    const char *new_name = lv_textarea_get_text(g_ta_a);
    char from[RLP_FM_PATH_MAX + 1U];
    char to[RLP_FM_PATH_MAX + 1U];
    if (!new_name || !new_name[0] ||
        !join_path(from, sizeof(from), s_fm_dir, s_sel_file.name) ||
        !join_path(to, sizeof(to), s_fm_dir, new_name)) {
        ui_show_toast("Invalid name");
        return;
    }
    esp_err_t err = rlp_fm_rename(from, to);
    s_fm_ren_open = false;
    if (err == ESP_OK) {
        snprintf(s_sel_file.name, sizeof(s_sel_file.name), "%s", new_name);
        s_apps_dirty = true;
        ui_show_toast("Renamed");
    } else {
        ui_show_toast("Rename failed");
    }
    ui_open_view(RLP_VIEW_FILE_SHEET);
}

static void on_fs_ren_cancel(lv_event_t *e) {
    (void)e;
    s_fm_ren_open = false;
    ui_open_view(RLP_VIEW_FILE_SHEET);
}

static void on_fs_delete(lv_event_t *e) {
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again",
                        s_sel_file.is_dir ? "Deletes folder and all files in it"
                                          : "Deletes file from card")) return;
    char full[RLP_FM_PATH_MAX + 1U];
    if (!join_path(full, sizeof(full), s_fm_dir, s_sel_file.name)) {
        ui_show_toast("Path too long");
        return;
    }
    if (rlp_fm_start_delete(full) == ESP_OK) {
        ui_open_view(RLP_VIEW_FILES);
    } else {
        ui_show_toast("Could not delete");
    }
}

/* To another board */
static void on_fs_send(lv_event_t *e) {
    (void)e;
    char full[RLP_FM_PATH_MAX + 1U];
    if (join_path(full, sizeof(full), s_fm_dir, s_sel_file.name)) ui_peer_send(full);
    else ui_show_toast("Path too long");
}

void ui_render_file_sheet(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame(s_sel_file.is_dir ? "Folder" : "File", RLP_VIEW_FILES, true, &cw, &ch);
    lv_coord_t bh = ui_btn_h();

    if (s_fm_ren_open) {
        lv_coord_t bw = 68;
        lv_coord_t iw = cw - 2 * (bw + UI_GAP);
        g_ta_a = ui_input(body, 0, 14, iw, bh, "New name", s_sel_file.name, false);
        ui_btn_surface(body, iw + UI_GAP, 14, bw, bh, "Cancel", on_fs_ren_cancel, NULL);
        ui_btn_accent(body, cw - bw, 14, bw, bh, "Save", on_fs_ren_save, NULL);
        g_kb = ui_attach_kb(false, on_fs_ren_save, on_fs_ren_cancel);
        lv_keyboard_set_textarea(g_kb, g_ta_a);
        return;
    }

    const lv_coord_t sw = s_sel_file.is_dir ? 0 : 76;
    lv_obj_t *nm = ui_label(body, 0, 6, cw - sw, &lv_font_montserrat_14, p.text, s_sel_file.name);
    ui_one_line(nm, &lv_font_montserrat_14);
    if (sw) ui_btn_surface(body, cw - 70, 4, 70, 38, "Send", on_fs_send, NULL);
    char sz[16];
    if (s_sel_file.is_dir) snprintf(sz, sizeof(sz), "Folder");
    else fmt_bytes(sz, sizeof(sz), s_sel_file.size);
    ui_label(body, 0, 26, cw, UI_FONT_S, p.muted, sz);

    lv_coord_t y = 48;
    lv_coord_t hw = (cw - UI_GAP) / 2;
    if (!s_sel_file.is_dir) {
        const bool app = is_bin_name(s_sel_file.name);
        if (app) ui_btn_accent(body, 0, y, hw, bh, "Install", on_fs_install, NULL);
        ui_btn_surface(body, app ? hw + UI_GAP : 0, y, app ? hw : cw, bh,
                       rlp_cf_is_name(s_sel_file.name) ? "Decrypt" : "Encrypt", on_fs_seal, NULL);
        y += bh + UI_GAP;
    }
    ui_btn_surface(body, 0, y, hw, bh, "Copy", on_fs_copy, NULL);
    ui_btn_surface(body, hw + UI_GAP, y, hw, bh, "Move", on_fs_move, NULL);
    y += bh + UI_GAP;
    ui_btn_surface(body, 0, y, hw, bh, "Rename", on_fs_ren_open, NULL);
    ui_btn_danger(body, hw + UI_GAP, y, hw, bh, "Delete", on_fs_delete, NULL);
}

/* =========================================================================
 * INSTALL PROGRESS (every source, including web uploads)
 * ========================================================================= */
static void on_inst_cancel(lv_event_t *e) {
    (void)e;
    if (rlp_launcher_bkp_is_restoring()) rlp_launcher_bkp_cancel();
    else rlp_inst_cancel();
    ui_show_toast("Cancelling...");
}

static void on_inst_done_back(lv_event_t *e) {
    (void)e;
    ui_open_view(RLP_VIEW_HOME);
}

void ui_render_install(void) {
    lv_coord_t cw, ch;
    rlp_inst_status_t ist;
    rlp_inst_get_status(&ist);
    rlp_bkp_status_t bks;
    rlp_launcher_bkp_get_status(&bks);
    bool active = ist.busy || bks.restoring;

    lv_obj_t *body = ui_frame("Install", RLP_VIEW_HOME, !active, &cw, &ch);
    if (bks.restoring) {
        ui_progress_card(body, cw, ch - 8, "Launcher backup", bks.msg, bks.pct, 0, 0,
                         "Do not unplug power", "Cancel", on_inst_cancel, true);
    } else if (ist.busy) {
        ui_progress_card(body, cw, ch - 8, ist.name[0] ? ist.name : "Installing",
                         ist.msg[0] ? ist.msg : "Working...", ist.pct,
                         ist.done_kb, ist.total_kb,
                         "RESET brings you back to " RLP_BRAND_NAME, "Cancel", on_inst_cancel, true);
    } else {
        ui_progress_card(body, cw, ch - 8,
                         g_last_inst_name[0] ? g_last_inst_name : "Install",
                         g_last_inst_msg[0] ? g_last_inst_msg : (g_last_inst_ok ? "Done" : "Stopped"),
                         g_last_inst_ok ? 100U : 0U, 0, 0,
                         NULL, "Home", on_inst_done_back, false);
    }
}
