#include "ui_priv.h"
#include "ui_text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "diagnostics_manager/crash_report.h"
#include "diagnostics_manager/diagnostics_manager.h"
#include "diagnostics_manager/plain_code.h"
#include "display/ili9341_driver.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "hardware_manager/hardware_manager.h"
#include "logging_manager/logging_manager.h"
#include "network_manager/network_manager.h"
#include "network_manager/relay.h"
#include "network_manager/vpn.h"
#include "pad.h"
#include "nvs.h"
#include "storage_manager/storage_manager.h"
#include "system_manager/clock.h"
#include "system_manager/destruct.h"
#include "system_manager/flash_boost.h"
#include "system_manager/system_manager.h"
#include "touchscreen/xpt2046_driver.h"
#include "update_manager/crypto_verify.h"
#include "update_manager/ota_txn.h"
#include "update_manager/update_manager.h"
#include "vault/vault.h"
#include "board.h"
#include "hardware_manager/board_find.h"
#include "network_manager/http_stream.h"
#include "web_ui/web_server.h"
#include "web_ui/web_tls.h"

#if CONFIG_IDF_TARGET_ESP32
#define RLP_HAS_LCD_BOOST 1 /* See lcd_boost() in ili9341_driver.c */
#else
#define RLP_HAS_LCD_BOOST 0
#endif
static uint16_t s_wifi_pg     = 0;
static uint16_t s_rel_pg      = 0;
static uint16_t s_log_pg      = 0;
static uint16_t s_space_pg    = 0;
static uint8_t  s_ds_size_idx = 2; /* 0=none, 1=128K, 2=512K, 3=1M */
static uint8_t  s_ds_type_idx = 0; /* 0=SPIFFS, 1=LittleFS, 2=FAT */
static char     s_ssid_raw[33];
static char     s_ssid_san[64];

typedef enum {
    SD_MODE_MENU = 0,
    SD_MODE_SET_CONFIRM,
    SD_MODE_CODE_PROMPT,
    SD_MODE_GRACE,
} sd_mode_t;

typedef enum {
    SD_ACT_NONE = 0,
    SD_ACT_REMOTE,
    SD_ACT_DECOY, SD_ACT_CARD, SD_ACT_DISABLE,
    SD_ACT_DEAD_LOCK, SD_ACT_LOCK_START, SD_ACT_LOCK_SLEEP, SD_ACT_UNLOCK,
    SD_ACT_DAYS,
    SD_ACT_CHECKIN,
    SD_ACT_FIRE,
    SD_ACT_CLEAR,
} sd_act_t;

#define SD_PAGES 7U
static sd_mode_t s_sd_mode = SD_MODE_MENU;
static sd_act_t  s_sd_act = SD_ACT_NONE;
static uint16_t  s_sd_pg = 0;
static uint8_t   s_sd_next_days = 0;
static rlp_view_t s_clock_back = RLP_VIEW_HOME;
static void find_group(rlp_view_t v);
static void selftest_enter(void);
static bool      s_sd_from_grace = false;
static char      s_sd_first[RLP_DEAD_CODE_MAX + 2U];

static const uint8_t k_dead_days[6] = { 0U, 1U, 3U, 7U, 14U, 30U };

/* Single-page Wi-Fi scan buffer */
static rlp_wifi_ap_t s_wifi_page[UI_PER_MAX];
static size_t        s_wifi_page_cnt = 0;
static size_t        s_wifi_total    = 0;

static const uint32_t k_data_sizes[4] = { 0U, 128U * 1024U, 512U * 1024U, 1024U * 1024U };
static const char    *k_data_sz_lbl[4] = { "None", "128 KB", "512 KB", "1 MB" };
static const uint8_t  k_data_types[3] = { 0x82U, 0x83U, 0x81U };
static const char    *k_data_tp_lbl[3] = { "SPIFFS", "LittleFS", "FAT" };
static const uint8_t  k_sleep_vals[5] = { 0U, 30U, 60U, 120U, 240U };

static const char *data_subtype_name(uint8_t subtype) {
    if (subtype == 0x81U) return "FAT";
    if (subtype == 0x82U) return "SPIFFS";
    if (subtype == 0x83U) return "LittleFS";
    return "Data";
}

static void load_wifi_page(void) {
    s_wifi_page_cnt = 0;
    s_wifi_total = 0;
    rlp_wifi_ap_t *tmp = (rlp_wifi_ap_t *)malloc(sizeof(rlp_wifi_ap_t) * RLP_MAX_WIFI_SCAN);
    if (!tmp) return;
    size_t nap = rlp_net_get_scan_results(tmp, RLP_MAX_WIFI_SCAN);
    const rlp_config_t *cfg = rlp_cfg_get();
    s_wifi_total = nap + cfg->saved_net_count;
    uint8_t per = (uint8_t)((ui_is_big() ? 1U : 2U) + (ui_is_tall() ? 1U : 0U));
    uint16_t n_pages = s_wifi_total > 0U ? (uint16_t)((s_wifi_total + per - 1U) / per) : 1U;
    if (s_wifi_pg >= n_pages) s_wifi_pg = 0;
    size_t first = (size_t)s_wifi_pg * per;
    for (size_t i = 0; i < per && (first + i) < nap; ++i) {
        s_wifi_page[i] = tmp[first + i];
        s_wifi_page_cnt++;
    }
    free(tmp);
}

void ui_cfg_on_enter(rlp_view_t v, rlp_view_t prev) {
    if (prev == RLP_VIEW_DESTRUCT && v != RLP_VIEW_DESTRUCT) {
        memset(s_sd_first, 0, sizeof(s_sd_first));
        s_sd_mode = SD_MODE_MENU;
        s_sd_act = SD_ACT_NONE;
        s_sd_from_grace = false;
    }
    if (v != prev && prev != RLP_VIEW_GROUP) find_group(v);
    if (v == RLP_VIEW_CLOCK && prev != v) s_clock_back = prev == RLP_VIEW_GROUP ? prev : RLP_VIEW_HOME;
    if (v == RLP_VIEW_SELFTEST && prev != v) selftest_enter();
#if RLP_HAS_RGB
    if (prev == RLP_VIEW_SELFTEST && v != prev) rlp_hw_set_rgb(false, false, false);
#endif
    if (v == RLP_VIEW_WIFI) load_wifi_page();
    if (v == RLP_VIEW_APP_SPACE && prev != RLP_VIEW_APP_SPACE) s_space_pg = 0;
    if (v == RLP_VIEW_DESTRUCT && prev != RLP_VIEW_DESTRUCT) {
        rlp_destruct_status_t dst;
        rlp_destruct_get(&dst);
        if (!dst.grace) {
            memset(s_sd_first, 0, sizeof(s_sd_first));
            s_sd_mode = SD_MODE_MENU;
            s_sd_act = SD_ACT_NONE;
            s_sd_pg = 0;
            s_sd_from_grace = false;
        }
    }
}

static void start_gh_op(int op) {
    if (!rlp_net_is_connected()) {
        ui_show_toast("Connect Wi-Fi first");
        return;
    }
    ui_show_toast(rlp_gh_trigger_async(op) ? "Working..." : "Busy: try again");
}

/* =========================================================================
 * SETTINGS HUB (value rows, paged)
 * ========================================================================= */
static void on_toggle_unsigned_row(lv_event_t *e) {
    bool cur = rlp_sec_get_allow_unsigned_apps();
    if (!cur) {
        if (!ui_at_board()) return;
        ui_palette_t p = ui_pal();
        if (!ui_confirm_tap(e, p.surface, p.text, "Tap again: On",
                            "Apps can read Wi-Fi passwords")) return;
        rlp_sec_set_allow_unsigned_apps(true);
        ui_show_toast("Unsigned apps on");
    } else {
        rlp_sec_set_allow_unsigned_apps(false);
        ui_show_toast("Unsigned apps off");
    }
    g_refresh_view = true;
}

/* =========================================================================
 * WI-FI
 * ========================================================================= */
static void set_ssid_field(const char *raw) {
    snprintf(s_ssid_raw, sizeof(s_ssid_raw), "%s", raw ? raw : "");
    rlp_ui_text_sanitize(s_ssid_san, sizeof(s_ssid_san), s_ssid_raw);
    if (g_ta_a) ui_field_set(g_ta_a, s_ssid_san);
}

static void on_wifi_scan(lv_event_t *e) {
    (void)e;
    if (g_kb) lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    esp_err_t err = rlp_net_start_scan();
    g_was_scanning = (err == ESP_OK);
    ui_show_toast(err == ESP_OK ? "Scanning..." : "Scan failed");
    g_refresh_view = true;
}

static void on_wifi_join(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    if (g_kb) lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    if (!g_ta_a) return;
    const char *typed = lv_textarea_get_text(g_ta_a);
    const char *ssid = (s_ssid_raw[0] != '\0' && strcmp(typed, s_ssid_san) == 0)
                       ? s_ssid_raw : typed;
    const char *pass = g_ta_b ? lv_textarea_get_text(g_ta_b) : "";
    rlp_net_connect(ssid, pass, true);
    ui_show_toast("Connecting...");
    g_refresh_view = true;
}

static void on_wifi_off(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    rlp_net_disconnect();
    ui_show_toast("Disconnected");
    g_refresh_view = true;
}

static void on_wifi_ap_pick(lv_event_t *e) {
    size_t idx = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx < s_wifi_page_cnt) {
        set_ssid_field(s_wifi_page[idx].ssid);
        if (!s_wifi_page[idx].open && g_kb && g_ta_b) {
            lv_obj_clear_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(g_kb);
            lv_keyboard_set_textarea(g_kb, g_ta_b);
        }
    }
}

static void on_wifi_saved_pick(lv_event_t *e) {
    if (!ui_at_board()) return;
    size_t idx = (size_t)(uintptr_t)lv_event_get_user_data(e);
    const rlp_config_t *cfg = rlp_cfg_get();
    if (idx < cfg->saved_net_count) {
        rlp_net_connect(cfg->saved_nets[idx].ssid, cfg->saved_nets[idx].password, false);
        ui_show_toast("Connecting saved...");
        g_refresh_view = true;
    }
}

static void on_wifi_forget(lv_event_t *e) {
    if (!ui_at_board()) return;
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Sure?", "Forgets saved network")) return;
    size_t idx = (size_t)(uintptr_t)lv_event_get_user_data(e);
    rlp_config_t *cfg = rlp_cfg_get();
    if (idx < cfg->saved_net_count) {
        rlp_cfg_remove_wifi(cfg, cfg->saved_nets[idx].ssid);
        rlp_cfg_save_scrubbed();
        ui_show_toast("Network forgotten");
        g_refresh_view = true;
    }
}

static void on_wifi_prev(lv_event_t *e) { (void)e; if (s_wifi_pg > 0U) s_wifi_pg--; ui_open_view(RLP_VIEW_WIFI); }
static void on_wifi_next(lv_event_t *e) {
    (void)e;
    uint8_t per = (uint8_t)((ui_is_big() ? 1U : 2U) + (ui_is_tall() ? 1U : 0U));
    uint16_t n_pages = s_wifi_total > 0U ? (uint16_t)((s_wifi_total + per - 1U) / per) : 1U;
    if (s_wifi_pg + 1U < n_pages) s_wifi_pg++;
    ui_open_view(RLP_VIEW_WIFI);
}

void ui_render_wifi(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Wi-Fi", RLP_VIEW_GROUP, true, &cw, &ch);
    rlp_net_status_t ns;
    rlp_net_get_status(&ns);
    lv_coord_t bh = ui_btn_h();
    lv_coord_t hw = (cw - UI_GAP) / 2;

    g_ta_a = ui_input(body, 0, 4, hw, bh, "Network", "", false);
    set_ssid_field(ns.ssid);
    g_ta_b = ui_input(body, hw + UI_GAP, 4, hw, bh, "Password", "", true);

    lv_coord_t y = 4 + bh + UI_GAP;
    g_dyn_lbl = ui_label(body, 0, y, cw, UI_FONT_S,
                         ns.connected ? p.accent : p.muted, "");
    ui_one_line(g_dyn_lbl, UI_FONT_S);
    ui_set_san(g_dyn_lbl, ns.connected ? ns.ip
               : ns.scanning ? "Scanning..."
               : ns.last_error[0] ? ns.last_error
               : "Offline. Tap Scan.");
    y += 16;

    uint8_t per = (uint8_t)((ui_is_big() ? 1U : 2U) + (ui_is_tall() ? 1U : 0U));
    size_t first = (size_t)s_wifi_pg * per;
    const rlp_config_t *cfg = rlp_cfg_get();
    size_t nap_total = (s_wifi_total >= cfg->saved_net_count)
                       ? (s_wifi_total - cfg->saved_net_count) : 0U;

    lv_coord_t rh = 40;
    if (s_wifi_total == 0U) {
        ui_label(body, 0, y + 6, cw, UI_FONT_S, p.muted,
                 "Tap Scan to list nearby 2.4 GHz networks.");
    } else {
        for (size_t i = 0; i < per && (first + i) < s_wifi_total; ++i) {
            size_t gi = first + i;
            if (gi < nap_total && i < s_wifi_page_cnt) {
                ui_row_t r;
                memset(&r, 0, sizeof(r));
                snprintf(r.title, sizeof(r.title), "%.32s", s_wifi_page[i].ssid);
                snprintf(r.sub, sizeof(r.sub), "%d dBm  %s",
                         (int)s_wifi_page[i].rssi, s_wifi_page[i].open ? "Open" : "Locked");
                snprintf(r.tag, sizeof(r.tag), "Pick");
                ui_row_btn(body, 0, y + (lv_coord_t)i * (rh + UI_GAP), cw, rh,
                           &r, on_wifi_ap_pick, (void *)(uintptr_t)i);
            } else {
                size_t si = gi - nap_total;
                if (si < cfg->saved_net_count) {
                    lv_coord_t dw = 58;
                    ui_row_t r;
                    memset(&r, 0, sizeof(r));
                    snprintf(r.title, sizeof(r.title), "%s", cfg->saved_nets[si].ssid);
                    snprintf(r.sub, sizeof(r.sub), "Saved");
                    ui_row_btn(body, 0, y + (lv_coord_t)i * (rh + UI_GAP), cw - dw - UI_GAP, rh,
                               &r, on_wifi_saved_pick, (void *)(uintptr_t)si);
                    ui_btn_danger(body, cw - dw, y + (lv_coord_t)i * (rh + UI_GAP), dw, rh,
                                  "Del", on_wifi_forget, (void *)(uintptr_t)si);
                }
            }
        }
    }

    lv_coord_t ny = ch - bh - 4;
    lv_coord_t bw = (cw - 3 * UI_GAP) / 4;
    ui_btn_surface(body, 0, ny, bw, bh, "Scan", on_wifi_scan, NULL);
    if (ns.connected) ui_btn_danger(body, bw + UI_GAP, ny, bw, bh, "Off", on_wifi_off, NULL);
    else ui_btn_accent(body, bw + UI_GAP, ny, bw, bh, "Join", on_wifi_join, NULL);
    ui_btn_surface(body, 2 * (bw + UI_GAP), ny, bw, bh, "Prev", on_wifi_prev, NULL);
    ui_btn_surface(body, 3 * (bw + UI_GAP), ny, bw, bh, "Next", on_wifi_next, NULL);

    g_kb = ui_attach_kb(false, NULL, NULL);
    lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
}

/* =========================================================================
 * WEB ACCESS (Off / Wi-Fi / Hotspot)
 * ========================================================================= */
static void set_web_mode(bool en, bool hotspot) {
    rlp_config_t *cfg = rlp_cfg_get();
    cfg->web_ui_enabled = en ? 1U : 0U;
    rlp_cfg_save();
    rlp_pref_set(RLP_PREF_HOTSPOT, hotspot ? 1U : 0U);
    if (!en) {
        rlp_web_stop();
        rlp_net_hotspot_stop();
        ui_show_toast("Web access off");
    } else if (hotspot) {
        esp_err_t err = rlp_net_hotspot_start();
        ui_show_toast(err == ESP_OK ? "Hotspot starting" : "Hotspot failed");
    } else {
        rlp_net_hotspot_stop();
        ui_show_toast("Web access on Wi-Fi");
    }
    g_refresh_view = true;
}

static void on_web_off(lv_event_t *e)     { (void)e; if (ui_at_board()) set_web_mode(false, false); }
static void on_web_wifi(lv_event_t *e)    { (void)e; if (ui_at_board()) set_web_mode(true, false); }
static void on_web_hotspot(lv_event_t *e) { (void)e; if (ui_at_board()) set_web_mode(true, true); }

void ui_render_web_access(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Web access", RLP_VIEW_GROUP, true, &cw, &ch);
    const rlp_config_t *cfg = rlp_cfg_get();
    bool hs_pref = (rlp_pref_get(RLP_PREF_HOTSPOT) != 0U);
    lv_coord_t bh = ui_btn_h();
    lv_coord_t bw = (cw - 2 * UI_GAP) / 3;

    if (!cfg->web_ui_enabled) ui_btn_accent(body, 0, 6, bw, bh, "Off", on_web_off, NULL);
    else ui_btn_surface(body, 0, 6, bw, bh, "Off", on_web_off, NULL);

    if (cfg->web_ui_enabled && !hs_pref) ui_btn_accent(body, bw + UI_GAP, 6, bw, bh, "Wi-Fi", on_web_wifi, NULL);
    else ui_btn_surface(body, bw + UI_GAP, 6, bw, bh, "Wi-Fi", on_web_wifi, NULL);

    if (cfg->web_ui_enabled && hs_pref) ui_btn_accent(body, 2 * (bw + UI_GAP), 6, bw, bh, "Hotspot", on_web_hotspot, NULL);
    else ui_btn_surface(body, 2 * (bw + UI_GAP), 6, bw, bh, "Hotspot", on_web_hotspot, NULL);

    lv_obj_t *card = ui_panel(body, 0, 12 + bh, cw, ch - bh - 20, &p);
    lv_coord_t iw = cw - 16;
    lv_coord_t ih = ch - bh - 36;
    lv_coord_t ew = 76;
    lv_coord_t ey = ih - bh;
    g_dyn_lbl = ui_label(card, 0, 0, iw, &lv_font_montserrat_14, p.text, "");
    lv_label_set_long_mode(g_dyn_lbl, LV_LABEL_LONG_WRAP);
    g_dyn_sub = ui_label(card, 0, 36, iw, UI_FONT_S, p.muted, "");
    ui_one_line(g_dyn_sub, UI_FONT_S);
    g_dyn_sub2 = ui_label(card, 0, 53, iw, UI_FONT_S, p.muted, "");
    ui_one_line(g_dyn_sub2, UI_FONT_S);
    const bool tall = ui_is_tall();
    g_dyn_extra = ui_label(card, 0, tall ? ey - 20 : ey + (bh - 15) / 2, tall ? iw : iw - ew - UI_GAP,
                           UI_FONT_S, p.muted, "");
    ui_one_line(g_dyn_extra, UI_FONT_S);
    ui_btn_surface(card, iw - ew, ey, ew, bh, "Edit",
                   ui_on_nav, (void *)(uintptr_t)RLP_VIEW_HOTSPOT);
    ui_cfg_update_live();
}

/* =========================================================================
 * HOTSPOT SETTINGS
 * ========================================================================= */
static void hs_saved_toast(void) {
    bool on = rlp_net_hotspot_info(NULL, NULL, NULL);
    ui_show_toast(on ? "Saved. Join again." : "Saved");
}

static void on_hs_save(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    if (g_kb) lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    if (!g_ta_a || !g_ta_b) return;
    esp_err_t err = rlp_net_hotspot_set(lv_textarea_get_text(g_ta_a),
                                        lv_textarea_get_text(g_ta_b), -1);
    if (err == ESP_OK) {
        hs_saved_toast();
        g_refresh_view = true;
    } else if (err == ESP_ERR_INVALID_ARG) {
        ui_show_toast("Name 1-32, password 8-63");
    } else {
        ui_show_toast("Could not save");
    }
}

static void on_hs_new_pass(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    if (g_kb) lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    esp_err_t err = rlp_net_hotspot_set(NULL, "", -1);
    if (err == ESP_OK) {
        hs_saved_toast();
        g_refresh_view = true;
    } else {
        ui_show_toast("Could not save");
    }
}

static void on_hs_toggle_hide(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    if (g_kb) lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    rlp_ap_cfg_t c;
    rlp_net_hotspot_cfg(&c);
    esp_err_t err = rlp_net_hotspot_set(NULL, NULL, c.hidden ? 0 : 1);
    memset(&c, 0, sizeof(c));
    if (err == ESP_OK) {
        hs_saved_toast();
        g_refresh_view = true;
    } else {
        ui_show_toast("Could not save");
    }
}

void ui_render_hotspot(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Hotspot", RLP_VIEW_WEB_ACCESS, true, &cw, &ch);
    rlp_ap_cfg_t c;
    rlp_net_hotspot_cfg(&c);
    lv_coord_t bh = ui_btn_h();
    lv_coord_t hw = (cw - UI_GAP) / 2;

    ui_label(body, 0, 2, hw, UI_FONT_S, p.muted, "Name");
    ui_label(body, hw + UI_GAP, 2, hw, UI_FONT_S, p.muted, "Password");
    g_ta_a = ui_input(body, 0, 18, hw, bh, "Name", c.name, false);
    lv_textarea_set_max_length(g_ta_a, 32);
    g_ta_b = ui_input(body, hw + UI_GAP, 18, hw, bh, "Password", c.pass, false);
    lv_textarea_set_max_length(g_ta_b, RLP_AP_PASS_MAX);
    bool hidden = c.hidden;
    memset(&c, 0, sizeof(c));

    lv_obj_t *note = ui_label(body, 0, 18 + bh + 6, cw, UI_FONT_S, p.muted,
                              "Hidden names must be typed on each device.");
    ui_note(note);

    lv_coord_t by = ch - bh - 4;
    lv_coord_t ry = by - bh - UI_GAP;
    ui_btn_surface(body, 0, ry, hw, bh, "New password", on_hs_new_pass, NULL);
    ui_btn_surface(body, hw + UI_GAP, ry, hw, bh,
                   hidden ? "Name: Hidden" : "Name: Shown", on_hs_toggle_hide, NULL);
    ui_btn_accent(body, 0, by, cw, bh, "Save", on_hs_save, NULL);

    g_kb = ui_attach_kb(false, NULL, NULL);
    lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
}

/* =========================================================================
 * PRIVACY
 * ========================================================================= */
static void on_priv_mac(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    uint32_t v = rlp_pref_get(RLP_PREF_PRIVATE_MAC) ? 0U : 1U;
    rlp_pref_set(RLP_PREF_PRIVATE_MAC, v);
    rlp_net_privacy_changed();
    ui_show_toast(v ? "Private address: On" : "Private address: Off");
    g_refresh_view = true;
}

static void on_priv_clock(lv_event_t *e) {
    (void)e;
    uint32_t v = rlp_pref_get(RLP_PREF_AUTO_CLOCK) ? 0U : 1U;
    rlp_pref_set(RLP_PREF_AUTO_CLOCK, v);
    rlp_http_clock_changed();
    ui_show_toast(v ? "Clock from internet: On" : "Clock from internet: Off");
    g_refresh_view = true;
}

static void on_priv_clear_logs(lv_event_t *e) {
    ui_palette_t p = ui_pal();
    if (!ui_confirm_tap(e, p.surface, p.text, "Tap again",
                        "Deletes logs and reports")) return;
    rlp_diag_clear_traces();
    ui_show_toast("Logs cleared");
    g_refresh_view = true;
}

void ui_render_privacy(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Privacy", RLP_VIEW_GROUP, true, &cw, &ch);
    lv_coord_t rh = ui_btn_h();
    lv_coord_t y = 6;
    ui_value_row(body, 0, y, cw, rh, "Private address",
                 rlp_pref_get(RLP_PREF_PRIVATE_MAC) ? "On" : "Off", on_priv_mac, NULL);
    y += rh + UI_GAP;
    ui_value_row(body, 0, y, cw, rh, "Clock from internet",
                 rlp_pref_get(RLP_PREF_AUTO_CLOCK) ? "On" : "Off", on_priv_clock, NULL);
    y += rh + UI_GAP;
    ui_value_row(body, 0, y, cw, rh, "Clear logs", "Clear", on_priv_clear_logs, NULL);
    y += rh + UI_GAP;
    lv_obj_t *note = ui_label(body, 0, y, cw, UI_FONT_S, p.muted,
                              "Private address: every Wi-Fi network sees another one.");
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
}

/* =========================================================================
 * DISPLAY (brightness, sleep, flip 180, big buttons, 4 presets)
 * ========================================================================= */
static void on_bright_changed(lv_event_t *e) {
    uint8_t v = (uint8_t)lv_slider_get_value(lv_event_get_target(e));
    rlp_cfg_get()->brightness = v;
    rlp_lcd_set_brightness(v);
    if (g_bl_lbl) lv_label_set_text_fmt(g_bl_lbl, "Brightness: %u%%", (unsigned)((v * 100U) / 255U));
}

static void on_bright_saved(lv_event_t *e) { (void)e; rlp_cfg_save(); }

static void on_sleep_cycle(lv_event_t *e) {
    (void)e;
    rlp_config_t *cfg = rlp_cfg_get();
    size_t idx = 0;
    for (size_t i = 0; i < 5; ++i) {
        if (cfg->sleep_timeout_s == k_sleep_vals[i]) { idx = i; break; }
    }
    cfg->sleep_timeout_s = k_sleep_vals[(idx + 1U) % 5U];
    rlp_cfg_save();
    g_refresh_view = true;
}

static void on_flip_180(lv_event_t *e) {
    (void)e;
    rlp_config_t *cfg = rlp_cfg_get();
    cfg->rotation = (cfg->rotation == 3U) ? 1U : 3U;
    cfg->touch_invert_x = cfg->touch_invert_x ? 0U : 1U;
    cfg->touch_invert_y = cfg->touch_invert_y ? 0U : 1U;
    ui_apply_display_cfg();
    rlp_cfg_save();
    ui_open_view(RLP_VIEW_DISPLAY);
}

static void on_upright(lv_event_t *e) {
    (void)e;
    rlp_pref_set(RLP_PREF_UPRIGHT, rlp_pref_get(RLP_PREF_UPRIGHT) ? 0U : 1U);
    ui_apply_display_cfg();
    ui_open_view(RLP_VIEW_DISPLAY);
}

static void on_big_toggle(lv_event_t *e) {
    (void)e;
    rlp_config_t *cfg = rlp_cfg_get();
    cfg->ui_big_mode = cfg->ui_big_mode ? 0U : 1U;
    rlp_cfg_save();
    ui_open_view(RLP_VIEW_DISPLAY);
}

static void set_preset(const ui_palette_t *p) {
    rlp_config_t *cfg = rlp_cfg_get();
    cfg->theme_bg = p->bg;
    cfg->theme_surface = p->surface;
    cfg->theme_accent = p->accent;
    cfg->theme_text = p->text;
    rlp_cfg_save();
}

static void on_preset_cycle(lv_event_t *e) {
    (void)e;
    size_t cnt = 0;
    const ui_palette_t *list = ui_presets(&cnt);
    set_preset(&list[(size_t)(ui_preset_idx() + 1) % cnt]); /* After own colours comes the first one */
    ui_open_view(RLP_VIEW_DISPLAY);
}

void ui_render_display(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Display", RLP_VIEW_GROUP, true, &cw, &ch);
    const rlp_config_t *cfg = rlp_cfg_get();

    char bbuf[24];
    snprintf(bbuf, sizeof(bbuf), "Brightness: %u%%", (unsigned)((cfg->brightness * 100U) / 255U));
    g_bl_lbl = ui_label(body, 0, 4, cw, UI_FONT_S, p.muted, bbuf);

    lv_obj_t *sl = lv_slider_create(body);
    lv_obj_set_size(sl, cw - 8, 16);
    lv_obj_set_pos(sl, 4, 24);
    lv_slider_set_range(sl, 25, 255);
    lv_slider_set_value(sl, cfg->brightness, LV_ANIM_OFF);
    ui_style_slider(sl, &p);
    lv_obj_add_event_cb(sl, on_bright_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(sl, on_bright_saved, LV_EVENT_RELEASED, NULL);

    lv_coord_t bh = ui_btn_h();
    lv_coord_t hw = (cw - UI_GAP) / 2;
    const lv_coord_t gap = ui_is_big() ? 4 : UI_GAP;
    lv_coord_t y = ui_is_big() ? 50 : 52;
    char sbuf[24];
    if (cfg->sleep_timeout_s > 0U) snprintf(sbuf, sizeof(sbuf), "Sleep: %u s", (unsigned)cfg->sleep_timeout_s);
    else snprintf(sbuf, sizeof(sbuf), "Sleep: Off");
    ui_btn_surface(body, 0, y, hw, bh, sbuf, on_sleep_cycle, NULL);
    ui_btn_surface(body, hw + UI_GAP, y, hw, bh, cfg->rotation == 3U ? "Flip: 180" : "Flip: Off",
                   on_flip_180, NULL);
    y += bh + gap;
    ui_btn_surface(body, 0, y, hw, bh, cfg->ui_big_mode ? "Buttons: Big" : "Buttons: Std",
                   on_big_toggle, NULL);
    ui_btn_surface(body, hw + UI_GAP, y, hw, bh, p.name, on_preset_cycle, NULL);
    y += bh + gap;
    ui_btn_surface(body, 0, y, cw, bh, rlp_pref_get(RLP_PREF_UPRIGHT) ? "Upright: On" : "Upright: Off",
                   on_upright, NULL);
}

/* =========================================================================
 * CLOCK
 * ========================================================================= */
static void clock_zone_step(uint32_t step) {
    uint32_t n = rlp_clock_zone_count();
    rlp_pref_set(RLP_PREF_TIME_ZONE, (rlp_pref_get(RLP_PREF_TIME_ZONE) + step) % n);
    rlp_clock_apply_zone();
    ui_open_view(RLP_VIEW_CLOCK);
}

static void on_zone_prev(lv_event_t *e) { (void)e; clock_zone_step(rlp_clock_zone_count() - 1U); }
static void on_zone_next(lv_event_t *e) { (void)e; clock_zone_step(1U); }
static void on_clock_12h(lv_event_t *e) {
    (void)e;
    rlp_pref_set(RLP_PREF_CLOCK_12H, rlp_pref_get(RLP_PREF_CLOCK_12H) ? 0U : 1U);
    ui_open_view(RLP_VIEW_CLOCK);
}

static void clock_update(void) {
    char art[RLP_CLOCK_ART_SIZE], date[32];
    struct tm t;
    bool h12 = rlp_pref_get(RLP_PREF_CLOCK_12H) != 0U;
    bool ok = rlp_clock_now(&t);
    rlp_clock_fmt_art(art, ok ? &t : NULL, h12);
    if (ok) rlp_clock_fmt_date(date, sizeof(date), &t, h12);
    else snprintf(date, sizeof(date), "%s", rlp_net_is_connected() ? "Getting the time..." : "Needs Wi-Fi for the time");
    /* Redraw only what changed. */
    if (strcmp(lv_label_get_text(g_dyn_lbl), art) != 0) lv_label_set_text(g_dyn_lbl, art);
    if (strcmp(lv_label_get_text(g_dyn_sub), date) != 0) lv_label_set_text(g_dyn_sub, date);
    if (g_prog_bar) ui_bar_set(g_prog_bar, ok ? (uint8_t)((t.tm_sec % 60) * 100 / 59) : 0U);
}

void ui_render_clock(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Clock", s_clock_back, true, &cw, &ch);
    lv_coord_t bh = ui_btn_h();

    g_dyn_lbl = ui_label(body, (cw - RLP_CLOCK_ART_COLS * 8) / 2, 14, RLP_CLOCK_ART_COLS * 8,
                         &lv_font_unscii_8, p.accent, "");
    lv_obj_set_style_text_line_space(g_dyn_lbl, 0, 0);
    g_dyn_sub = ui_label(body, 0, 80, cw, &lv_font_montserrat_14, p.text, "");
    lv_obj_set_style_text_align(g_dyn_sub, LV_TEXT_ALIGN_CENTER, 0);
    g_prog_bar = ui_bar(body, 0, 108, cw, 0);

    lv_coord_t y = ch - bh - 4;
    lv_coord_t aw = 48, fw = 64;
    lv_coord_t zw = cw - 2 * aw - fw - 3 * UI_GAP;
    ui_btn_surface(body, 0, y, aw, bh, LV_SYMBOL_LEFT, on_zone_prev, NULL);
    lv_obj_t *z = ui_label(body, aw + UI_GAP, y + (bh - 16) / 2, zw, &lv_font_montserrat_14, p.text,
                           rlp_clock_zone(rlp_pref_get(RLP_PREF_TIME_ZONE))->name);
    lv_obj_set_style_text_align(z, LV_TEXT_ALIGN_CENTER, 0);
    ui_btn_surface(body, aw + zw + 2 * UI_GAP, y, aw, bh, LV_SYMBOL_RIGHT, on_zone_next, NULL);
    ui_btn_surface(body, cw - fw, y, fw, bh, rlp_pref_get(RLP_PREF_CLOCK_12H) ? "12 h" : "24 h",
                   on_clock_12h, NULL);
    clock_update();
}

/* =========================================================================
 * START-UP (Auto-start countdown + RESET button mode)
 * ========================================================================= */
static void on_startup_pick(lv_event_t *e) {
    uint32_t sec = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    rlp_pref_set(RLP_PREF_AUTOSTART, sec);
    ui_show_toast(sec > 0U ? "Auto-start saved" : "Starts in launcher");
    ui_open_view(RLP_VIEW_STARTUP);
}

static void on_startup_reset_mode(lv_event_t *e) {
    rlp_reset_mode_t m = (rlp_reset_mode_t)(uintptr_t)lv_event_get_user_data(e);
    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    if (m == RLP_RESET_STAY && dst.lock_start) {
        ui_show_toast("Off while it locks at every start");
        return;
    }
    esp_err_t err = rlp_update_set_reset_mode(m);
    if (err == ESP_OK) {
        ui_show_toast(m == RLP_RESET_STAY ? "RESET stays in app" : "RESET goes to OverSeer");
    } else if (err == ESP_ERR_NOT_SUPPORTED) {
        ui_show_toast("Needs USB bootloader update");
    } else {
        ui_show_toast("Could not save setting");
    }
    ui_open_view(RLP_VIEW_STARTUP);
}

void ui_render_startup(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Autostart, RESET", RLP_VIEW_GROUP, true, &cw, &ch);
    uint32_t cur = rlp_pref_get(RLP_PREF_AUTOSTART);
    bool big = ui_is_big();
    lv_coord_t bh = ui_btn_h();
    lv_coord_t qw = (cw - 3 * UI_GAP) / 4;
    const uint32_t opts[4] = { 0U, 3U, 5U, 10U };
    const char *lbls[4] = { "Off", "3 s", "5 s", "10 s" };

    ui_label(body, 0, big ? 2 : 4, cw, UI_FONT_S, p.muted,
             "Start in app after power-on");
    lv_coord_t y = big ? 19 : 22;
    for (int i = 0; i < 4; ++i) {
        lv_coord_t x = i * (qw + UI_GAP);
        if (cur == opts[i]) ui_btn_accent(body, x, y, qw, bh, lbls[i], on_startup_pick, (void *)(uintptr_t)opts[i]);
        else ui_btn_surface(body, x, y, qw, bh, lbls[i], on_startup_pick, (void *)(uintptr_t)opts[i]);
    }
    y += bh + (big ? 3 : 4);
    ui_label(body, 0, y, cw, UI_FONT_S, p.muted,
             "Any touch stops it.");

    y += big ? 23 : 26;
    ui_label(body, 0, y, cw, UI_FONT_S, p.muted, "RESET button");
    y += big ? 17 : 18;
    if (!rlp_update_reset_mode_supported()) {
        lv_obj_t *l = ui_label(body, 0, y + 6, cw, &lv_font_montserrat_14, p.muted,
                               "Needs USB bootloader update");
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        return;
    }

    rlp_reset_mode_t rm = rlp_update_get_reset_mode();
    lv_coord_t hw = (cw - UI_GAP) / 2;
    if (rm == RLP_RESET_HOME) {
        ui_btn_accent(body, 0, y, hw, bh, "To OverSeer", on_startup_reset_mode, (void *)(uintptr_t)RLP_RESET_HOME);
        ui_btn_surface(body, hw + UI_GAP, y, hw, bh, "Stay in app", on_startup_reset_mode, (void *)(uintptr_t)RLP_RESET_STAY);
    } else {
        ui_btn_surface(body, 0, y, hw, bh, "To OverSeer", on_startup_reset_mode, (void *)(uintptr_t)RLP_RESET_HOME);
        ui_btn_accent(body, hw + UI_GAP, y, hw, bh, "Stay in app", on_startup_reset_mode, (void *)(uintptr_t)RLP_RESET_STAY);
        lv_obj_t *ht = ui_label(body, 0, y + bh + (big ? 5 : 6), cw, UI_FONT_S, p.muted,
                                "Back: press RESET, then hold BOOT while the light is green.");
        lv_label_set_long_mode(ht, LV_LABEL_LONG_WRAP);
    }
}

/* =========================================================================
 * APP SPACE & DATA SIZE
 * ========================================================================= */
static void on_space_backup(lv_event_t *e) {
    (void)e;
    esp_err_t err = rlp_data_start_backup();
    ui_show_toast(err == ESP_OK ? "Saving data..." : "Could not save data");
    g_refresh_view = true;
}

static void on_space_restore(lv_event_t *e) {
    if (!ui_confirm_tap(e, ui_pal().surface, ui_pal().text, "Tap again",
                        "Replaces current app data")) return;
    esp_err_t err = rlp_data_start_restore();
    ui_show_toast(err == ESP_OK ? "Restoring data..." : "No saved data found");
    g_refresh_view = true;
}

static void on_space_clear(lv_event_t *e) {
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again", "Erases app data and settings")) return;
    esp_err_t err = rlp_data_start_clear();
    ui_show_toast(err == ESP_OK ? "Clearing data..." : "Could not clear data");
    g_refresh_view = true;
}

static void on_space_remove_app(lv_event_t *e) {
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again", "Removes installed app")) return;
    esp_err_t err = rlp_inst_remove_app();
    ui_show_toast(err == ESP_OK ? "App removed" : "Could not remove app");
    g_refresh_view = true;
}

static void on_space_bkp_restore(lv_event_t *e) {
    if (!ui_confirm_tap(e, ui_pal().surface, ui_pal().text, "Tap again",
                        "Restores launcher from the card")) return;
    if (rlp_launcher_bkp_start_restore_latest() == ESP_OK) {
        ui_open_view(RLP_VIEW_INSTALL);
    } else {
        ui_show_toast("No valid backup on card");
    }
}

static void on_space_keep_toggle(lv_event_t *e) {
    (void)e;
    uint32_t v = rlp_pref_get(RLP_PREF_KEEP_DATA) ? 0U : 1U;
    rlp_pref_set(RLP_PREF_KEEP_DATA, v);
    ui_show_toast(v ? "Keep app data: On" : "Keep app data: Off");
    g_refresh_view = true;
}

static void on_space_keep_apps_toggle(lv_event_t *e) {
    (void)e;
    uint32_t v = rlp_pref_get(RLP_PREF_KEEP_APPS) ? 0U : 1U;
    rlp_pref_set(RLP_PREF_KEEP_APPS, v);
    ui_show_toast(v ? "Keep apps on card: On" : "Keep apps on card: Off");
    g_refresh_view = true;
}

static void on_space_prev(lv_event_t *e) { (void)e; if (s_space_pg > 0U) s_space_pg--; ui_open_view(RLP_VIEW_APP_SPACE); }
static void on_space_next(lv_event_t *e) { (void)e; if (s_space_pg < 1U) s_space_pg++; ui_open_view(RLP_VIEW_APP_SPACE); }

void ui_render_app_space(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("App space", RLP_VIEW_GROUP, true, &cw, &ch);
    rlp_data_status_t ds;
    rlp_data_get_status(&ds);
    if (ds.busy) {
        ui_progress_card(body, cw, ch - 8, "App data", ds.msg, ds.pct, 0, 0,
                         "Do not unplug power", NULL, NULL, false);
        return;
    }

    rlp_space_plan_t plan;
    rlp_space_current(&plan);
    uint32_t data_bytes = 0U;
    for (uint8_t i = 0; i < plan.count && i < RLP_SPACE_MAX_DATA; ++i) data_bytes += plan.data[i].size;

    /* Usage bar */
    ui_bar(body, 0, 7, cw, (unsigned)((data_bytes / 1024U) * 100U / ((plan.wide ? RLP_WIDE_SPACE : RLP_SPACE_SIZE) / 1024U)));

    char sum[80];
    snprintf(sum, sizeof(sum), "App: %lu KB   Data: %lu KB (%s)",
             (unsigned long)(plan.app_size / 1024U),
             (unsigned long)(data_bytes / 1024U),
             plan.count > 0U ? data_subtype_name(plan.data[0].subtype) : "None");
    ui_one_line(ui_label(body, 0, 22, cw, UI_FONT_S, p.muted, sum), UI_FONT_S);

    lv_coord_t bh = ui_btn_h();
    lv_coord_t hw = (cw - UI_GAP) / 2;
    lv_coord_t y = 42;
    if (s_space_pg == 0U) {
        lv_obj_t *b_save = ui_btn_surface(body, 0, y, hw, bh, "Save data", on_space_backup, NULL);
        lv_obj_t *rb = ui_btn_surface(body, hw + UI_GAP, y, hw, bh, "Restore data", on_space_restore, NULL);
        if (!rlp_data_has_backup()) ui_disable_btn(rb);
        y += bh + UI_GAP;
        lv_obj_t *b_clr = ui_btn_danger(body, 0, y, hw, bh, "Clear data", on_space_clear, NULL);
        if (plan.count == 0U && !plan.own_nvs) { ui_disable_btn(b_save); ui_disable_btn(b_clr); }
        ui_btn_accent(body, hw + UI_GAP, y, hw, bh, "Data size", ui_on_nav, (void *)(uintptr_t)RLP_VIEW_DATA_SIZE);
    } else {
        ui_btn_danger(body, 0, y, hw, bh, "Remove app", on_space_remove_app, NULL);
        lv_obj_t *bb = ui_btn_surface(body, hw + UI_GAP, y, hw, bh, ui_is_tall() ? "Restore" : "Restore launcher", on_space_bkp_restore, NULL);
        if (!rlp_launcher_bkp_has_any()) ui_disable_btn(bb);
        y += bh + UI_GAP;
        if (ui_is_tall()) {
            ui_btn_surface(body, 0, y, cw, bh,
                           rlp_pref_get(RLP_PREF_KEEP_DATA) ? "Keep app data: On" : "Keep app data: Off",
                           on_space_keep_toggle, NULL);
            y += bh + UI_GAP;
            ui_btn_surface(body, 0, y, cw, bh,
                           rlp_pref_get(RLP_PREF_KEEP_APPS) ? "Keep apps on card: On" : "Keep apps on card: Off",
                           on_space_keep_apps_toggle, NULL);
        } else {
            ui_btn_surface(body, 0, y, hw, bh,
                           rlp_pref_get(RLP_PREF_KEEP_DATA) ? "Keep data: On" : "Keep data: Off",
                           on_space_keep_toggle, NULL);
            ui_btn_surface(body, hw + UI_GAP, y, hw, bh,
                           rlp_pref_get(RLP_PREF_KEEP_APPS) ? "Keep apps: On" : "Keep apps: Off",
                           on_space_keep_apps_toggle, NULL);
        }
    }
    ui_pager(body, ch - bh - 4, cw, s_space_pg, 2U, on_space_prev, on_space_next, NULL, NULL, false);
}

static void on_ds_size(lv_event_t *e) {
    (void)e;
    s_ds_size_idx = (uint8_t)((s_ds_size_idx + 1U) % 4U);
    ui_open_view(RLP_VIEW_DATA_SIZE);
}

static void on_ds_type(lv_event_t *e) {
    (void)e;
    s_ds_type_idx = (uint8_t)((s_ds_type_idx + 1U) % 3U);
    ui_open_view(RLP_VIEW_DATA_SIZE);
}

static void on_ds_apply(lv_event_t *e) {
    if (!ui_confirm_tap(e, ui_pal().accent, ui_pal().accent_fg, "Tap again",
                        "Erases app data; keeps app")) return;
    uint32_t sz = k_data_sizes[s_ds_size_idx];
    uint8_t tp = (sz == 0U) ? 0U : k_data_types[s_ds_type_idx];
    esp_err_t err = rlp_data_start_resize(tp, sz);
    if (err == ESP_OK) ui_open_view(RLP_VIEW_APP_SPACE);
    else ui_show_toast("Resize refused");
}

void ui_render_data_size(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Data size", RLP_VIEW_APP_SPACE, true, &cw, &ch);
    lv_coord_t bh = ui_btn_h();
    ui_value_row(body, 0, 8, cw, bh, "Size", k_data_sz_lbl[s_ds_size_idx], on_ds_size, NULL);
    ui_value_row(body, 0, 14 + bh, cw, bh, "Format",
                 s_ds_size_idx == 0U ? "None" : k_data_tp_lbl[s_ds_type_idx], on_ds_type, NULL);
    ui_label(body, 0, 22 + 2 * bh, cw, UI_FONT_S, p.muted,
             "Erases the app's data. The app stays.");
    rlp_space_plan_t plan;
    rlp_space_current(&plan);
    if (plan.count > 0U) {
        char now[64];
        snprintf(now, sizeof(now), "Now: %lu KB %s", (unsigned long)(plan.data[0].size / 1024U),
                 data_subtype_name(plan.data[0].subtype));
        ui_label(body, 0, 24 + 2 * bh + (ui_is_tall() ? 2 : 1) * lv_font_get_line_height(UI_FONT_S), cw, UI_FONT_S, p.muted, now);
    }
    ui_btn_accent(body, 0, ch - bh - 4, cw, bh, "Apply", on_ds_apply, NULL);
}

/* =========================================================================
 * LAUNCHER UPDATE, PROMPT, RELEASES & RELEASE NOTES (keeps key approval safe)
 * ========================================================================= */
static void on_gh_check(lv_event_t *e)   { (void)e; start_gh_op(3); }
static void on_gh_rels(lv_event_t *e)    { (void)e; start_gh_op(2); }
static void on_gh_test(lv_event_t *e)    { (void)e; start_gh_op(1); }
static void on_dl_cancel(lv_event_t *e)  { (void)e; rlp_gh_cancel_download(); ui_show_toast("Cancelling..."); }
static void on_upd_now(lv_event_t *e) {
    (void)e;
    if (!rlp_crypto_has_pubkey()) {
        ui_open_view(RLP_VIEW_UPDATE_NO_KEY);
        return;
    }
    if (rlp_gh_get_pending_release(&g_ui_rel)) {
        rlp_gh_start_download_install(&g_ui_rel, false);
        ui_open_view(RLP_VIEW_UPDATE);
    }
}
static void on_upd_no_key(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    if (rlp_gh_get_pending_release(&g_ui_rel)) {
        rlp_gh_start_download_install(&g_ui_rel, true);
        ui_open_view(RLP_VIEW_UPDATE);
    }
}
static void on_upd_later(lv_event_t *e)   { (void)e; rlp_gh_remind_later(); ui_open_view(RLP_VIEW_HOME); }
static void on_upd_decline(lv_event_t *e) { (void)e; rlp_gh_decline_update(); ui_open_view(RLP_VIEW_HOME); }
static void on_upd_notes(lv_event_t *e) {
    (void)e;
    if (rlp_gh_get_pending_release(&g_ui_rel)) {
        snprintf(g_note_title, sizeof(g_note_title), "%s", g_ui_rel.tag);
        snprintf(g_note_body, sizeof(g_note_body), "%s",
                 g_ui_rel.notes[0] ? g_ui_rel.notes : "(No release notes)");
        ui_open_view(RLP_VIEW_RELEASE_NOTES);
    }
}
static void on_key_approve(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    esp_err_t err = rlp_crypto_approve_pending_pubkey();
    ui_show_toast(err == ESP_OK ? "Signing key approved" : "Approve failed");
    g_refresh_view = true;
}
static void on_key_reject(lv_event_t *e) {
    if (!ui_at_board()) return;
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again", "Rejects pending key")) return;
    rlp_crypto_reject_pending_pubkey();
    ui_show_toast("Pending key rejected");
    g_refresh_view = true;
}
static void on_key_remove(lv_event_t *e) {
    if (!ui_at_board()) return;
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again",
                        "Updates go unchecked then")) return;
    esp_err_t err = rlp_crypto_remove_key();
    ui_show_toast(err == ESP_OK ? "Key removed" : "Could not remove");
    g_refresh_view = true;
}
static void on_upd_rollback(lv_event_t *e) {
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again", "Restores previous version")) return;
    const rlp_ota_status_t *ota = rlp_update_get_status();
    if (!ota->pending_verify && ota->home_layout &&
        (!ota->alt_img_valid || rlp_update_is_launcher_name(ota->alt_name))) {
        if (rlp_launcher_bkp_start_restore_latest() == ESP_OK) {
            ui_open_view(RLP_VIEW_INSTALL);
            return;
        }
    }
    const esp_err_t err = rlp_update_rollback_and_reboot();
    if (err == ESP_ERR_INVALID_VERSION) ui_vault_old_launcher(true);
    else if (err != ESP_OK) ui_show_toast("No backup available");
}

void ui_render_update(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame(ui_is_tall() ? "Update" : "Launcher update", RLP_VIEW_GROUP, true, &cw, &ch);
    const rlp_fw_meta_t *fw = rlp_update_get_meta();
    rlp_gh_status_t gs;
    rlp_gh_get_status(&gs);
    rlp_key_info_t ki;
    rlp_crypto_get_key_info(&ki);
    lv_coord_t bh = ui_btn_h();

    if (gs.downloading) {
        ui_progress_card(body, cw, ch - 8, "Launcher update", gs.status_msg, gs.download_pct,
                         0, 0, "Do not unplug power", "Cancel", on_dl_cancel, true);
        return;
    }

    if (ki.pending_approval) {
        ui_set_san_fmt(ui_label(body, 0, 6, cw, &lv_font_montserrat_14, p.text, ""),
                       "Approve signing key?");
        ui_set_san_fmt(ui_label(body, 0, 28, cw, UI_FONT_S, p.muted, ""),
                       "Fingerprint: %s", ki.pending_fp);
        lv_coord_t hw = (cw - UI_GAP) / 2;
        ui_btn_accent(body, 0, 56, hw, bh, "Approve", on_key_approve, NULL);
        ui_btn_danger(body, hw + UI_GAP, 56, hw, bh, "Reject", on_key_reject, NULL);
        return;
    }

    ui_set_san_fmt(ui_label(body, 0, 2, cw, &lv_font_montserrat_14, p.text, ""),
                   "Version %s  (Key: %s)", fw->version, rlp_crypto_has_pubkey() ? "Yes" : "No");
    lv_obj_t *sl = ui_label(body, 0, 22, cw, UI_FONT_S, p.muted, gs.status_msg);
    if (ki.provisioned) ui_one_line(sl, UI_FONT_S);
    else lv_label_set_long_mode(sl, LV_LABEL_LONG_WRAP);

    lv_coord_t hw = (cw - UI_GAP) / 2;
    lv_coord_t y = ch - 2 * bh - UI_GAP - 4;
    if (ki.provisioned) {
        lv_coord_t ky = y - bh - UI_GAP;
        const bool tall = ui_is_tall();
        lv_obj_t *kl = ui_label(body, 0, tall ? ky - 20 : ky + (bh - 15) / 2, tall ? cw : hw,
                                UI_FONT_S, p.muted, "");
        ui_one_line(kl, UI_FONT_S);
        ui_set_san_fmt(kl, "ID: %s", ki.key_id);
        ui_btn_danger(body, hw + UI_GAP, ky, hw, bh, "Remove key", on_key_remove, NULL);
    }
    if (gs.update_available) {
        ui_btn_accent(body, 0, y, hw, bh, "Review", ui_on_nav, (void *)(uintptr_t)RLP_VIEW_UPDATE_PROMPT);
    } else {
        ui_btn_accent(body, 0, y, hw, bh, "Check", on_gh_check, NULL);
    }
    ui_btn_surface(body, hw + UI_GAP, y, hw, bh, "Releases", ui_on_nav, (void *)(uintptr_t)RLP_VIEW_RELEASES);
    y += bh + UI_GAP;
    ui_btn_surface(body, 0, y, hw, bh, "Source", ui_on_nav, (void *)(uintptr_t)RLP_VIEW_REPO);
    ui_btn_danger(body, hw + UI_GAP, y, hw, bh, "Rollback", on_upd_rollback, NULL);
}

void ui_render_update_prompt(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Update ready", RLP_VIEW_HOME, true, &cw, &ch);
    if (!rlp_gh_get_pending_release(&g_ui_rel)) {
        ui_open_view(RLP_VIEW_UPDATE);
        return;
    }
    ui_set_san_fmt(ui_label(body, 0, 6, cw, &lv_font_montserrat_14, p.text, ""),
                   "%s -> %s", rlp_update_get_meta()->version, g_ui_rel.tag);
    ui_set_san_fmt(ui_label(body, 0, 28, cw, UI_FONT_S, p.muted, ""),
                   "%lu KB  Manifest: %s  Sig: %s",
                   (unsigned long)(g_ui_rel.asset_size / 1024U),
                   g_ui_rel.manifest_url[0] ? "Yes" : "No",
                   g_ui_rel.sig_url[0] ? "Yes" : "No");

    char app[RLP_INST_NAME_MAX + 1U];
    if (rlp_inst_app_name(app, sizeof(app))) {
        const bool card = rlp_storage_sd_available();
        lv_obj_t *l = ui_label(body, 0, ui_is_tall() ? 64 : 48, cw, UI_FONT_S, card ? p.muted : p.text, "");
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        ui_set_san_fmt(l, !card ? "%.24s will be removed: the update needs its space, and there is no SD card to keep it on."
                          : rlp_sec_get_allow_unsigned_apps()
                              ? "The update needs the space of %.24s. It is kept on the SD card and installed again afterwards."
                              : "The update needs the space of %.24s. It is kept on the SD card. Install it again afterwards.", app);
    }

    lv_coord_t bh = ui_btn_h();
    lv_coord_t hw = (cw - UI_GAP) / 2;
    lv_coord_t y = ch - 2 * bh - UI_GAP - 4;
    ui_btn_accent(body, 0, y, hw, bh, "Update now", on_upd_now, NULL);
    ui_btn_surface(body, hw + UI_GAP, y, hw, bh, "Later", on_upd_later, NULL);
    y += bh + UI_GAP;
    ui_btn_surface(body, 0, y, hw, bh, "Notes", on_upd_notes, NULL);
    ui_btn_danger(body, hw + UI_GAP, y, hw, bh, "Decline", on_upd_decline, NULL);
}

void ui_render_update_no_key(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("No update key", RLP_VIEW_UPDATE_PROMPT, true, &cw, &ch);
    if (!rlp_gh_get_pending_release(&g_ui_rel)) {
        ui_open_view(RLP_VIEW_UPDATE);
        return;
    }
    ui_set_san_fmt(ui_label(body, 0, 4, cw, &lv_font_montserrat_14, p.text, ""),
                   "Nobody checked who made %s", g_ui_rel.tag);
    /* From the address of the file itself: the source setting may have changed since the check */
    char from[84] = "the source";
    static const char kHub[] = "https://github.com/";
    if (strncmp(g_ui_rel.asset_url, kHub, sizeof(kHub) - 1U) == 0) {
        const char *a = g_ui_rel.asset_url + sizeof(kHub) - 1U;
        const char *b = strchr(a, '/');
        const char *c = b ? strchr(b + 1, '/') : NULL;
        if (c) snprintf(from, sizeof(from), "%.*s", (int)(c - a), a);
    }
    lv_obj_t *l = ui_label(body, 0, ui_is_tall() ? 46 : 28, cw, UI_FONT_S, p.muted, "");
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    ui_set_san_fmt(l, "Without a key, OverSeer cannot tell if this file is genuine. A fake one controls the board "
                      "and can read your saved passwords. Continue only if you trust %s.",
                   from);
    lv_coord_t bh = ui_btn_h();
    lv_coord_t hw = (cw - UI_GAP) / 2;
    ui_btn_danger(body, 0, ch - bh - 4, hw, bh, "Install anyway", on_upd_no_key, NULL);
    ui_btn_surface(body, hw + UI_GAP, ch - bh - 4, hw, bh, "Cancel", ui_on_nav,
                   (void *)(uintptr_t)RLP_VIEW_UPDATE_PROMPT);
}

void ui_render_release_notes(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame(g_note_title[0] ? g_note_title : "Notes", RLP_VIEW_UPDATE, true, &cw, &ch);
    lv_obj_t *card = ui_panel(body, 0, 6, cw, ch - 12, &p);
    lv_obj_t *l = ui_label(card, 0, 0, cw - 16, UI_FONT_S, p.text, g_note_body);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
}

static void on_rel_pick(lv_event_t *e) {
    size_t idx = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (!rlp_gh_get_release(idx, &g_ui_rel)) return;
    snprintf(g_note_title, sizeof(g_note_title), "%s", g_ui_rel.tag);
    snprintf(g_note_body, sizeof(g_note_body), "%s",
             g_ui_rel.notes[0] ? g_ui_rel.notes : "(No release notes)");
    ui_open_view(RLP_VIEW_RELEASE_NOTES);
}

static void on_rel_prev(lv_event_t *e) { (void)e; if (s_rel_pg > 0U) s_rel_pg--; ui_open_view(RLP_VIEW_RELEASES); }
static void on_rel_next(lv_event_t *e) {
    (void)e;
    size_t nr = rlp_gh_release_count();
    uint8_t per = ui_per_page();
    uint16_t n_pages = nr > 0U ? (uint16_t)((nr + per - 1U) / per) : 1U;
    if (s_rel_pg + 1U < n_pages) s_rel_pg++;
    ui_open_view(RLP_VIEW_RELEASES);
}

void ui_render_releases(void) {
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Releases", RLP_VIEW_UPDATE, true, &cw, &ch);
    size_t nr = rlp_gh_release_count();
    lv_coord_t bh = ui_btn_h();
    lv_coord_t nav_y = ch - bh - 4;
    uint8_t per = ui_per_page();
    uint16_t n_pages = nr > 0U ? (uint16_t)((nr + per - 1U) / per) : 1U;
    if (nr == 0U) {
        ui_empty_state(body, 6, cw, nav_y - 12, "No releases loaded yet.", "Load", on_gh_rels, NULL);
    } else {
        size_t first = (size_t)s_rel_pg * per;
        lv_coord_t rh = 42;
        for (size_t i = 0; i < per && (first + i) < nr; ++i) {
            if (!rlp_gh_get_release(first + i, &g_ui_rel)) continue;
            ui_row_t r;
            memset(&r, 0, sizeof(r));
            snprintf(r.title, sizeof(r.title), "%s", g_ui_rel.tag);
            snprintf(r.sub, sizeof(r.sub), "%lu KB  %s",
                     (unsigned long)(g_ui_rel.asset_size / 1024U),
                     g_ui_rel.prerelease ? "Beta" : "Stable");
            snprintf(r.tag, sizeof(r.tag), "Notes");
            ui_row_btn(body, 0, 6 + (lv_coord_t)i * (rh + UI_GAP), cw, rh,
                       &r, on_rel_pick, (void *)(uintptr_t)(first + i));
        }
    }
    ui_pager(body, nav_y, cw, s_rel_pg, n_pages, on_rel_prev, on_rel_next, "Load", on_gh_rels, false);
}

/* =========================================================================
 * ADVANCED (Logs, Sys info, Calibrate, PIN, Source, Layout, Backup, Recovery, Reset, Wipe)
 * ========================================================================= */
static void on_adv_cal(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    if (g_board.touch == RLP_TOUCH_NONE) ui_show_toast("No touch chip found");
    else g_need_cal = true;
}
static void on_adv_board(lv_event_t *e) {
    if (!ui_at_board()) return;
    if (!ui_confirm_tap(e, ui_pal().surface, ui_pal().text, "Tap again", "Looks for all parts anew")) return;
    rlp_board_forget();
    ui_show_toast("At the next start");
}

static void on_adv_live(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    rlp_pref_set(RLP_PREF_LIVE, (rlp_pref_get(RLP_PREF_LIVE) + 1U) % 3U);
    g_refresh_view = true;
}
static void on_adv_reset(lv_event_t *e) {
    if (!ui_at_board()) return;
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again", "Resets settings, PAT & PIN")) return;
    rlp_cfg_reset_defaults();
    rlp_sec_clear_github_token();
    rlp_sec_clear_web_pin();
    rlp_web_reload_pin();
    ui_apply_display_cfg();
    rlp_lcd_set_brightness(rlp_cfg_get()->brightness);
    lv_obj_invalidate(lv_scr_act());
    ui_show_toast(rlp_vault_locked() ? "Reset. The locked vault stays" : "Settings reset");
    g_refresh_view = true;
}
static void on_adv_wipe(lv_event_t *e) {
    if (!ui_at_board()) return;
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again", "Settings, keys, files & app")) return;
    g_need_wipe = true;
}
/* Both taps at the board: the web page cannot do it. */
static void on_adv_format(lv_event_t *e) {
    if (!ui_at_board()) return;
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again", "Erases all files on the SD card")) return;
    g_need_format = true;
}
static void on_adv_all_files(lv_event_t *e) {
    (void)e;
    rlp_pref_set(RLP_PREF_ALL_FILES, rlp_pref_get(RLP_PREF_ALL_FILES) ? 0U : 1U);
    g_refresh_view = true;
}
static void on_adv_colors(lv_event_t *e) {
    (void)e;
    rlp_pref_set(RLP_PREF_LCD_COLORS, (rlp_pref_get(RLP_PREF_LCD_COLORS) + 1U) & 3U);
    rlp_lcd_apply_colors();
    g_refresh_view = true;
}
static void flip(rlp_pref_t p, const char *on, const char *off) {
    const uint32_t v = rlp_pref_get(p) ? 0U : 1U;
    rlp_pref_set(p, v);
    ui_show_toast(v ? on : off);
    g_refresh_view = true;
}
#if RLP_HAS_LCD_BOOST
static void on_adv_boost(lv_event_t *e) {
    (void)e;
    rlp_pref_set(RLP_PREF_LCD_BUS, 0U); /* Test the bus again */
    flip(RLP_PREF_LCD_BOOST, "Tuned at the next start", "Standard from the next start");
}
#endif
static void on_adv_eye(lv_event_t *e) {
    (void)e;
    flip(RLP_PREF_START_EYE, "Eye after power-on and RESET", "Starts without animation");
}
static void on_adv_idle(lv_event_t *e) {
    (void)e;
    flip(RLP_PREF_IDLE_EYE, rlp_cfg_get()->sleep_timeout_s ? "The eye watches when idle" : "Set a sleep time too",
         "Dark when idle");
}
#if RLP_HAS_RGB
static void on_adv_app_led(lv_event_t *e) {
    (void)e;
    flip(RLP_PREF_APP_LED, "Apps may use the light", "The light stays off in apps");
}
#endif
#if RLP_HAS_APP_FIX
static void on_adv_app_wifi(lv_event_t *e) {
    (void)e;
    flip(RLP_PREF_APP_WIFI, "Allowed from the next install", "Blocked from the next install");
}
static void on_adv_app_bt(lv_event_t *e) {
    (void)e;
    flip(RLP_PREF_APP_BT, "Allowed from the next install", "Blocked from the next install");
}
static void on_adv_app_mon(lv_event_t *e) {
    (void)e;
    const uint32_t v = (rlp_pref_get(RLP_PREF_APP_MON) + 1U) % (RLP_APP_MON_NET + 1U);
    rlp_pref_set(RLP_PREF_APP_MON, v);
    ui_show_toast(v == RLP_APP_MON_NET ? "USB and Wi-Fi from the next install" : v ? "USB from the next install" : "Not in new installs");
    g_refresh_view = true;
}
static void on_adv_app_touch(lv_event_t *e) {
    (void)e;
    flip(RLP_PREF_APP_TOUCH, rlp_pref_get(RLP_PREF_APP_MON) ? "Counts from the next install" : "Needs Apps: Monitor, too", "Not in new installs");
}
static void on_adv_turn(lv_event_t *e) {
    (void)e;
    const uint32_t on = rlp_pref_get(RLP_PREF_TURN_APPS) ? 0U : 1U;
    rlp_pref_set(RLP_PREF_TURN_APPS, on);
    ui_show_toast(on ? "Counts from the next install" : "New apps stay as they are");
    g_refresh_view = true;
}
#endif
static void on_remote_relay(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    if (rlp_relay_state() == RLP_RELAY_NONE) ui_show_toast("Set it up on the web page: Wi-Fi > Relay");
    else if (rlp_relay_enable(!rlp_relay_is_on()) != ESP_OK) ui_show_toast("Not saved");
    g_refresh_view = true;
}
static void on_remote_vpn(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    rlp_vpn_status_t v;
    rlp_vpn_get(&v);
    if (v.state == RLP_VPN_NONE) ui_show_toast("Set it up on the web page: Wi-Fi > WireGuard");
    else if (rlp_vpn_enable(v.state == RLP_VPN_OFF) != ESP_OK) ui_show_toast("Not saved");
    g_refresh_view = true;
}
static void on_acc_contrast(lv_event_t *e) {
    (void)e;
    size_t cnt = 0;
    const ui_palette_t *list = ui_presets(&cnt);
    set_preset(&list[ui_preset_idx() == (int)cnt - 1 ? 0U : cnt - 1U]); /* The last one is High contrast */
    ui_open_view(RLP_VIEW_GROUP);
}
static void on_acc_big(lv_event_t *e) {
    on_big_toggle(e);
    ui_open_view(RLP_VIEW_GROUP);
}
static void on_acc_msg(lv_event_t *e) {
    (void)e;
    rlp_pref_set(RLP_PREF_MSG_TIME, (rlp_pref_get(RLP_PREF_MSG_TIME) + 1U) % 3U);
    ui_show_toast("Messages stay this long. Time for a second tap grows, too");
    g_refresh_view = true;
}
static void on_acc_steady(lv_event_t *e) { (void)e; flip(RLP_PREF_STEADY, "Hold for a moment to tap", "Every touch counts"); }
static void on_acc_boot(lv_event_t *e) {
    (void)e;
    flip(RLP_PREF_BOOT_CTRL, "BOOT: short = next, hold = press", "BOOT: short = screen off, hold = control");
}
static void on_menu_home(lv_event_t *e) { (void)e; rlp_app_ui_show_home(); }
static void on_menu_app(lv_event_t *e) {
    (void)e;
    if (ui_get_installed_app_display(g_ui_app_name, sizeof(g_ui_app_name))) ui_launch_installed_app();
    else ui_show_toast("No app installed yet");
}
static void on_menu_recovery(lv_event_t *e) {
    (void)e;
    rlp_web_stop();
    rlp_net_stop();
    rlp_sys_set_state(RLP_SYS_RECOVERY);
    rlp_log_event(RLP_LOG_WARN, "boot", "RECOVERY MODE: chosen at the start");
    rlp_app_ui_show_recovery("Chosen at the start");
}

/* =========================================================================
 * SETTINGS: one table for all pages. A row can be on more than one page.
 * ========================================================================= */
static uint8_t  s_group    = UI_GROUP_SYSTEM;
static uint16_t s_group_pg = 0;

static const struct { const char *title, *sub; uint8_t parent; } k_groups[UI_GROUP_COUNT] = {
    [UI_GROUP_CONNECTION] = { "Connection",    "Wi-Fi, web, remote",    UI_GROUP_COUNT },
    [UI_GROUP_SCREEN]     = { "Screen",        "Light, accessibility",   UI_GROUP_COUNT },
    [UI_GROUP_APPS]       = { "Apps",          "Space, permissions",   UI_GROUP_COUNT },
    [UI_GROUP_START]      = { "Start-up",      "Autostart, recovery",   UI_GROUP_COUNT },
    [UI_GROUP_SECURITY]   = { "Security",      "Lock, vault, erase",    UI_GROUP_COUNT },
    [UI_GROUP_SYSTEM]     = { "System",        "Update, test, logs",    UI_GROUP_COUNT },
    [UI_GROUP_ACCESS]     = { "Accessibility", "",                      UI_GROUP_SCREEN },
    [UI_GROUP_REMOTE]     = { "Remote access", "",                      UI_GROUP_CONNECTION },
    [UI_GROUP_SETUP]      = { "First setup",   "",                      UI_GROUP_COUNT },
    [UI_GROUP_START_MENU] = { "Start menu",    "",                      UI_GROUP_COUNT },
};

static void on_group(lv_event_t *e) { ui_open_group((uint8_t)(uintptr_t)lv_event_get_user_data(e)); }

static const char *const k_onoff[]   = { "Off", "On" };
#if RLP_HAS_APP_FIX || RLP_HAS_RGB
static const char *const k_allowed[] = { "Blocked", "Allowed" };
#endif
static const char *const k_live[]    = { "Off", "View", "Control" };
static const char *const k_colors[]  = { "Normal", "Inverted", "Red-blue", "Both" };
static const char *const k_files[]   = { "Apps only", "All files" };
static const char *const k_idle[]    = { "Dark", "Eye" };
static const char *const k_msg[]     = { "3.5 s", "10 s", "Until a tap" };
static const char *const k_steady[]  = { "Normal", "Steady" };
static const char *const k_boot[]    = { "Screen off", "Control" };
#if RLP_HAS_LCD_BOOST
static const char *const k_boost[]   = { "Off", "Auto" };
#endif
#if RLP_HAS_APP_FIX
static const char *const k_mon[]     = { "Off", "USB", "USB+Wi-Fi" };
static const char *const k_touch[]   = { "Off", "Browser" };
static const char *const k_turn[]    = { "Off", "180 deg" };
#endif

/* What stands at the right: a fixed word, the word for the value of a preference, or what row_value() finds. */
enum { V_WORD = 0, V_PREF, V_WIFI, V_WEB, V_CLOCK, V_LOCK, V_START, V_SPACE, V_UNSIGNED, V_UPDATE, V_CRASH, V_BOARD,
       V_VAULT, V_RELAY, V_VPN, V_BIG, V_CONTRAST, V_LIGHT, V_APP };
#define G(x)    (uint16_t)(1U << UI_GROUP_##x)
#define G_TUNED 0x8000U /* Changes apps: only one board is known well enough for that */

typedef struct {
    const char    *name;
    const void    *val;   /* V_WORD: the word. V_PREF: the list of words */
    lv_event_cb_t  cb;    /* NULL: opens the view */
    uint16_t       groups;
    uint8_t        view;  /* or the group for on_group */
    uint8_t        kind, pref, count;
} row_t;
#define WORD(n, w, c, v, g)   { n, w, c, g, v, V_WORD, 0, 0 }
#define PREF(n, list, p, c, g) { n, list, c, g, 0, V_PREF, p, sizeof(list) / sizeof(list[0]) }
#define FIND(n, k, c, v, g)   { n, NULL, c, g, v, k, 0, 0 }

static const row_t k_rows[] = {
    WORD("OverSeer", "Open", on_menu_home, 0, G(START_MENU)),
    FIND("Start app", V_APP, on_menu_app, 0, G(START_MENU)),
    WORD("Recovery", "Open", on_menu_recovery, 0, G(START_MENU)),

    WORD("Accessibility", "Open", on_group, UI_GROUP_ACCESS, G(SCREEN) | G(SETUP)),
    FIND("Wi-Fi", V_WIFI, NULL, RLP_VIEW_WIFI, G(CONNECTION) | G(SETUP)),
    FIND("Web access", V_WEB, NULL, RLP_VIEW_WEB_ACCESS, G(CONNECTION)),
    WORD("Web PIN", "Edit", NULL, RLP_VIEW_PIN, G(CONNECTION) | G(SETUP)),
    WORD("Get apps", "Open", NULL, RLP_VIEW_GET_APPS, G(SETUP)),
    WORD("Remote access", "Open", on_group, UI_GROUP_REMOTE, G(CONNECTION)),
    PREF("Live screen", k_live, RLP_PREF_LIVE, on_adv_live, G(CONNECTION)),
    WORD("Other board", "Files, screen", NULL, RLP_VIEW_PEER, G(CONNECTION)),

    FIND("Relay", V_RELAY, on_remote_relay, 0, G(REMOTE)),
    FIND("WireGuard", V_VPN, on_remote_vpn, 0, G(REMOTE)),

    FIND("Display", V_LIGHT, NULL, RLP_VIEW_DISPLAY, G(SCREEN)),
    FIND("Clock", V_CLOCK, NULL, RLP_VIEW_CLOCK, G(SCREEN)),
    PREF("Idle screen", k_idle, RLP_PREF_IDLE_EYE, on_adv_idle, G(SCREEN)),
    WORD("Calibrate touch", "Run", on_adv_cal, 0, G(SCREEN)),
    PREF("Screen colors", k_colors, RLP_PREF_LCD_COLORS, on_adv_colors, G(SCREEN)),
#if RLP_HAS_LCD_BOOST
    PREF("Display boost", k_boost, RLP_PREF_LCD_BOOST, on_adv_boost, G(SCREEN)),
#endif

    FIND("Buttons and text", V_BIG, on_acc_big, 0, G(ACCESS)),
    FIND("High contrast", V_CONTRAST, on_acc_contrast, 0, G(ACCESS)),
    PREF("Messages stay", k_msg, RLP_PREF_MSG_TIME, on_acc_msg, G(ACCESS)),
    PREF("Touch", k_steady, RLP_PREF_STEADY, on_acc_steady, G(ACCESS)),
    PREF("BOOT button", k_boot, RLP_PREF_BOOT_CTRL, on_acc_boot, G(ACCESS)),
    PREF("Start animation", k_onoff, RLP_PREF_START_EYE, on_adv_eye, G(ACCESS) | G(START)),

    FIND("App space", V_SPACE, NULL, RLP_VIEW_APP_SPACE, G(APPS)),
#if RLP_HAS_APP_FIX
    PREF("Apps: Wi-Fi", k_allowed, RLP_PREF_APP_WIFI, on_adv_app_wifi, G(APPS) | G_TUNED),
    PREF("Apps: Bluetooth", k_allowed, RLP_PREF_APP_BT, on_adv_app_bt, G(APPS) | G_TUNED),
#endif
#if RLP_HAS_RGB
    PREF("Apps: LED light", k_allowed, RLP_PREF_APP_LED, on_adv_app_led, G(APPS)),
#endif
#if RLP_HAS_APP_FIX
    PREF("Apps: Monitor", k_mon, RLP_PREF_APP_MON, on_adv_app_mon, G(APPS) | G_TUNED),
    PREF("Apps: Touch", k_touch, RLP_PREF_APP_TOUCH, on_adv_app_touch, G(APPS) | G_TUNED),
    PREF("Turn new apps", k_turn, RLP_PREF_TURN_APPS, on_adv_turn, G(APPS) | G_TUNED),
#endif
    WORD("Find files", "From GitHub", NULL, RLP_VIEW_FIND, G(APPS)),
    PREF("Files list", k_files, RLP_PREF_ALL_FILES, on_adv_all_files, G(APPS)),

    FIND("Autostart, RESET", V_START, NULL, RLP_VIEW_STARTUP, G(START)),
    WORD("Recovery", "Open", NULL, RLP_VIEW_RECOVERY, G(START)),
    WORD("First setup", "Open", on_group, UI_GROUP_SETUP, G(START)),

    FIND("Lock, self-destruct", V_LOCK, NULL, RLP_VIEW_DESTRUCT, G(SECURITY)),
    FIND("Secrets vault", V_VAULT, NULL, RLP_VIEW_VAULT, G(SECURITY)),
    FIND("Unsigned apps", V_UNSIGNED, on_toggle_unsigned_row, 0, G(SECURITY)),
    WORD("Privacy", "Open", NULL, RLP_VIEW_PRIVACY, G(SECURITY)),
    WORD("Reset settings", "Clear", on_adv_reset, 0, G(SECURITY)),
    WORD("Format SD card", "Erase", on_adv_format, 0, G(SECURITY)),
    WORD("Wipe device", "Erase", on_adv_wipe, 0, G(SECURITY)),

    FIND("Launcher update", V_UPDATE, NULL, RLP_VIEW_UPDATE, G(SYSTEM)),
    WORD("Backup", "Save, restore", NULL, RLP_VIEW_CFG_BACKUP, G(SYSTEM)),
    WORD("Self-test", "Run", NULL, RLP_VIEW_SELFTEST, G(SYSTEM)),
    WORD("System info", "View", NULL, RLP_VIEW_SYS_INFO, G(SYSTEM)),
    WORD("Logs", "View", NULL, RLP_VIEW_LOGS, G(SYSTEM)),
    FIND("Last crash", V_CRASH, NULL, RLP_VIEW_CRASH, G(SYSTEM)),
    WORD("Update source", "Edit", NULL, RLP_VIEW_REPO, G(SYSTEM)),
    FIND("Board", V_BOARD, on_adv_board, 0, G(SYSTEM)),
    WORD("Flash layout", "View", NULL, RLP_VIEW_FLASH_LAYOUT, G(SYSTEM)),
};
#define ROWS (sizeof(k_rows) / sizeof(k_rows[0]))

static const char *row_value(const row_t *r, char *out, size_t cap) {
    out[0] = '\0';
    switch (r->kind) {
        case V_WORD: return (const char *)r->val;
        case V_PREF: return ((const char *const *)r->val)[rlp_pref_get((rlp_pref_t)r->pref) % r->count];
        case V_WEB: return !rlp_cfg_get()->web_ui_enabled ? "Off" : rlp_pref_get(RLP_PREF_HOTSPOT) ? "Hotspot" : "Wi-Fi";
        case V_CLOCK: return rlp_clock_zone(rlp_pref_get(RLP_PREF_TIME_ZONE))->name;
        case V_UNSIGNED: return k_onoff[rlp_sec_get_allow_unsigned_apps() ? 1 : 0];
        case V_CRASH: return rlp_crash_has() ? "View" : "None";
        case V_BOARD: return strncmp(g_board.id, "ESP32-", 6) == 0 ? g_board.id + 6 : g_board.id;
        case V_VAULT: return !rlp_vault_on() ? "Off" : rlp_vault_locked() ? "Locked" : "On";
        case V_RELAY: return rlp_relay_state_text(rlp_relay_state());
        case V_BIG: return ui_is_big() ? "Large" : "Standard";
        case V_LIGHT:
            snprintf(out, cap, "%u%%  %s", (unsigned)((rlp_cfg_get()->brightness * 100U) / 255U), ui_pal().name);
            break;
        case V_WIFI: {
            rlp_net_status_t ns;
            rlp_net_get_status(&ns);
            snprintf(out, cap, "%s", ns.connected ? ns.ssid : "Offline");
            break;
        }
        case V_LOCK: {
            rlp_destruct_status_t d;
            rlp_destruct_get(&d);
            if (!d.code_set) return "Off";
            if (d.days == 0U) return d.lock_sleep ? "When dark" : d.lock_start ? "At start" : "By hand";
            if (d.left_min < 1440U) return "<1 d left";
            snprintf(out, cap, "%lu d left", (unsigned long)(d.left_min / 1440U));
            break;
        }
        case V_START: {
            const uint32_t s = rlp_pref_get(RLP_PREF_AUTOSTART);
            if (s == 0U) return "Launcher";
            snprintf(out, cap, "App %lu s", (unsigned long)s);
            break;
        }
        case V_SPACE: {
            rlp_space_plan_t plan;
            rlp_space_current(&plan);
            snprintf(out, cap, "App %lu KB", (unsigned long)(plan.app_size / 1024U));
            break;
        }
        case V_UPDATE: {
            rlp_gh_status_t gs;
            rlp_gh_get_status(&gs);
            return gs.update_available ? "Update ready" : rlp_update_get_meta()->version;
        }
        case V_VPN: {
            rlp_vpn_status_t v;
            rlp_vpn_get(&v);
            return rlp_vpn_state_text(v.state);
        }
        case V_CONTRAST: {
            size_t cnt = 0;
            ui_presets(&cnt);
            return k_onoff[ui_preset_idx() == (int)cnt - 1 ? 1 : 0];
        }
        case V_APP:
            if (!ui_get_installed_app_display(out, cap)) return "None";
            break;
    }
    return out;
}

static bool in_group(const row_t *r, uint8_t g) {
    return (r->groups >> g & 1U) != 0U && (RLP_BOARD_TUNED || (r->groups & G_TUNED) == 0U);
}

/* Opened from somewhere else, such as the Home screen: Back goes to the page that has it. */
static void find_group(rlp_view_t v) {
    for (size_t i = 0; i < ROWS; ++i) {
        if (k_rows[i].cb || k_rows[i].view != (uint8_t)v) continue;
        for (uint8_t g = 0; g < UI_GROUP_HUB; ++g) {
            if (!in_group(&k_rows[i], g)) continue;
            if (g != s_group) s_group_pg = 0;
            s_group = g;
            return;
        }
    }
}

void ui_open_group(uint8_t group) {
    if (group != s_group) s_group_pg = 0;
    s_group = group;
    ui_open_view(RLP_VIEW_GROUP);
}

bool ui_group_back(void) {
    if (k_groups[s_group].parent == UI_GROUP_COUNT) return false;
    ui_open_group(k_groups[s_group].parent);
    return true;
}

void rlp_app_ui_show_setup(void) { ui_open_group(UI_GROUP_SETUP); }

void ui_render_settings(void) {
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Settings", RLP_VIEW_HOME, true, &cw, &ch);
    const lv_coord_t cols = ui_is_tall() ? 1 : 2, lines = UI_GROUP_HUB / cols;
    const lv_coord_t w = (cw - (cols - 1) * UI_GAP) / cols, h = (ch - 10 - (lines - 1) * UI_GAP) / lines;
    for (uint8_t g = 0; g < UI_GROUP_HUB; ++g) {
        ui_row_t r = { 0 };
        snprintf(r.title, sizeof(r.title), "%s", k_groups[g].title);
        snprintf(r.sub, sizeof(r.sub), "%s", k_groups[g].sub);
        ui_row_btn(body, (g % cols) * (w + UI_GAP), 6 + (g / cols) * (h + UI_GAP), w, h, &r, on_group, (void *)(uintptr_t)g);
    }
}

static void on_group_prev(lv_event_t *e) { (void)e; if (s_group_pg > 0U) s_group_pg--; ui_open_view(RLP_VIEW_GROUP); }
static void on_group_next(lv_event_t *e) { (void)e; s_group_pg++; ui_open_view(RLP_VIEW_GROUP); }

void ui_render_group(void) {
    lv_coord_t cw, ch;
    const bool out = s_group == UI_GROUP_SETUP || s_group == UI_GROUP_START_MENU;
    lv_obj_t *body = ui_frame(k_groups[s_group].title, out ? RLP_VIEW_HOME : RLP_VIEW_SETTINGS, true, &cw, &ch);
    size_t n = 0, at = 0;
    for (size_t i = 0; i < ROWS; ++i) n += in_group(&k_rows[i], s_group) ? 1U : 0U;
    /* No buttons for pages if all rows fit without them */
    lv_coord_t rh = ui_is_big() ? 52 : 44;
    size_t per = (size_t)((ch - 4) / (42 + UI_GAP));
    const bool one = !ui_is_big() ? n <= per : n <= (size_t)((ch - 4) / (rh + UI_GAP));
    if (one && !ui_is_big() && (lv_coord_t)n * (rh + UI_GAP) > ch - 4) rh = 42;
    if (!one) per = (size_t)((ch - ui_btn_h() - 10) / (rh + UI_GAP));
    const uint16_t pages = one ? 1U : (uint16_t)((n + per - 1U) / per);
    if (s_group_pg >= pages) s_group_pg = (uint16_t)(pages - 1U);
    const size_t first = one ? 0U : s_group_pg * per, last = one ? n : first + per;
    for (size_t i = 0; i < ROWS && at < last; ++i) {
        const row_t *r = &k_rows[i];
        if (!in_group(r, s_group)) continue;
        if (at++ < first) continue;
        char v[40];
        ui_value_row(body, 0, 6 + (lv_coord_t)(at - 1U - first) * (rh + UI_GAP), cw, rh, r->name, row_value(r, v, sizeof(v)),
                     r->cb ? r->cb : ui_on_nav, (void *)(uintptr_t)r->view);
    }
    if (!one) ui_pager(body, ch - ui_btn_h() - 4, cw, s_group_pg, pages, on_group_prev, on_group_next, NULL, NULL, false);
}

/* =========================================================================
 * SELF-TEST: what can be checked is checked, the rest is shown to be looked at
 * ========================================================================= */
static bool    s_t_touch;          /* The five fields for a finger */
static uint8_t s_t_hit, s_t_light;
static int8_t  s_t_card = -1;      /* -1: no card */
static const char k_probe[] = "/sdcard/.selftest";

static bool card_works(void) {
    char back[sizeof(k_probe)] = { 0 };
    FILE *f = fopen(k_probe, "wb");
    bool ok = f && fwrite(k_probe, 1, sizeof(k_probe), f) == sizeof(k_probe);
    if (f && fclose(f) != 0) ok = false;
    f = ok ? fopen(k_probe, "rb") : NULL;
    ok = f && fread(back, 1, sizeof(back), f) == sizeof(back) && memcmp(back, k_probe, sizeof(back)) == 0;
    if (f) fclose(f);
    remove(k_probe);
    return ok;
}

static void selftest_enter(void) {
    s_t_touch = false;
    s_t_light = 0;
    s_t_card = rlp_storage_sd_available() ? (card_works() ? 1 : 0) : -1;
    rlp_net_start_scan();
}

static void selftest_update(void) {
    const rlp_storage_info_t *st = rlp_storage_get_info();
    rlp_diag_refresh_metrics();
    char net[32];
    if (rlp_net_is_scanning()) snprintf(net, sizeof(net), "Looking...");
    else {
        rlp_wifi_ap_t *ap = malloc(sizeof(*ap) * RLP_MAX_WIFI_SCAN);
        const size_t n = ap ? rlp_net_get_scan_results(ap, RLP_MAX_WIFI_SCAN) : 0U;
        free(ap);
        if (n > 0U) snprintf(net, sizeof(net), "OK, %u networks", (unsigned)n);
        else snprintf(net, sizeof(net), "%s", rlp_net_is_connected() ? "OK, connected" : "No network found");
    }
    ui_set_san_fmt(g_dyn_lbl, "Settings: %s\nMemory: OK, %lu KB free\nSD card: %s\nWi-Fi: %s", st->nvs_ok ? "OK" : "Failed",
                   (unsigned long)(rlp_diag_get_report()->free_heap_bytes / 1024U),
                   s_t_card > 0 ? "OK, written and read" : s_t_card == 0 ? "Failed: cannot write" : "None", net);
}

static void on_t_touch(lv_event_t *e) {
    (void)e;
    s_t_touch = !s_t_touch;
    s_t_hit = 0;
    ui_open_view(RLP_VIEW_SELFTEST);
}
static void on_t_field(lv_event_t *e) {
    if (rlp_pad_is_down() || rlp_live_is_down()) {
        ui_show_toast("Use a finger on the screen");
        return;
    }
    s_t_hit |= (uint8_t)(1U << (uintptr_t)lv_event_get_user_data(e));
    if (s_t_hit == 0x1FU) {
        s_t_touch = false;
        ui_show_toast("Touch: OK in all places");
    }
    ui_open_view(RLP_VIEW_SELFTEST);
}
#if RLP_HAS_RGB
static void on_t_light(lv_event_t *e) {
    (void)e;
    s_t_light = (uint8_t)((s_t_light + 1U) % 4U);
    rlp_hw_set_rgb(s_t_light == 1U, s_t_light == 2U, s_t_light == 3U);
    ui_open_view(RLP_VIEW_SELFTEST);
}
#endif

void ui_render_selftest(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Self-test", RLP_VIEW_GROUP, true, &cw, &ch);
    const lv_coord_t bh = ui_btn_h();
    if (s_t_touch) {
        const lv_coord_t w = 64, x[5] = { 0, cw - w, (cw - w) / 2, 0, cw - w };
        const lv_coord_t y[5] = { 4, 4, (ch - bh) / 2, ch - bh - 4, ch - bh - 4 };
        for (uint8_t i = 0; i < 5U; ++i) {
            if (s_t_hit >> i & 1U) ui_btn_accent(body, x[i], y[i], w, bh, "OK", on_t_field, (void *)(uintptr_t)i);
            else ui_btn_surface(body, x[i], y[i], w, bh, "Tap", on_t_field, (void *)(uintptr_t)i);
        }
        return;
    }
    static const struct { const char *name; uint32_t bg, fg; } kBars[6] = {
        { "Red", 0xFF0000U, 0xFFFFFFU }, { "Green", 0x00FF00U, 0U }, { "Blue", 0x0000FFU, 0xFFFFFFU },
        { "White", 0xFFFFFFU, 0U }, { "Grey", 0x808080U, 0U }, { "Black", 0U, 0xFFFFFFU },
    };
    const lv_coord_t bw = cw / 6;
    for (int i = 0; i < 6; ++i) {
        lv_obj_t *b = lv_obj_create(body);
        lv_obj_set_size(b, bw, 34);
        lv_obj_set_pos(b, i * bw, 6);
        lv_obj_set_style_radius(b, 0, 0);
        lv_obj_set_style_border_width(b, 0, 0);
        lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(kBars[i].bg), 0);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_center(ui_label(b, 0, 0, 0, &lv_font_montserrat_12, kBars[i].fg, kBars[i].name));
    }
    g_dyn_lbl = ui_label(body, 0, 48, cw, &lv_font_montserrat_14, p.text, "");
    lv_obj_set_style_text_line_space(g_dyn_lbl, 5, 0);
    selftest_update();
    const bool touch = g_board.touch != RLP_TOUCH_NONE;
    lv_coord_t hw = cw;
#if RLP_HAS_RGB
    static const char *const kLight[4] = { "Light: Off", "Light: Red", "Light: Green", "Light: Blue" };
    if (touch) hw = (cw - UI_GAP) / 2;
    ui_btn_surface(body, cw - hw, ch - bh - 4, hw, bh, kLight[s_t_light], on_t_light, NULL);
#endif
    if (touch) ui_btn_accent(body, 0, ch - bh - 4, hw, bh, "Test touch", on_t_touch, NULL);
}

/* =========================================================================
 * SELF-DESTRUCT (code setup, settings with keypad, dead man's countdown)
 * ========================================================================= */
void ui_destruct_fmt_left(char *out, size_t cap, uint32_t left_min) {
    if (!out || cap == 0U) return;
    uint32_t d = left_min / 1440U;
    uint32_t h = (left_min % 1440U) / 60U;
    uint32_t m = left_min % 60U;
    if (d > 0U) snprintf(out, cap, "%lu d %lu h left", (unsigned long)d, (unsigned long)h);
    else if (h > 0U) snprintf(out, cap, "%lu h %lu m left", (unsigned long)h, (unsigned long)m);
    else snprintf(out, cap, "%lu m left", (unsigned long)m);
}

void ui_destruct_enter_cover(void) {
    memset(s_sd_first, 0, sizeof(s_sd_first));
    s_sd_mode = SD_MODE_GRACE;
    s_sd_act = SD_ACT_NONE;
    s_sd_from_grace = true;
}

bool ui_destruct_in_cover(void) {
    return s_sd_mode == SD_MODE_GRACE || (s_sd_mode == SD_MODE_CODE_PROMPT && s_sd_from_grace);
}

bool ui_destruct_handle_back(void) {
    if (s_sd_mode == SD_MODE_SET_CONFIRM) {
        memset(s_sd_first, 0, sizeof(s_sd_first));
        s_sd_mode = SD_MODE_MENU;
        ui_open_view(RLP_VIEW_DESTRUCT);
        return true;
    }
    if (s_sd_mode == SD_MODE_CODE_PROMPT) {
        rlp_destruct_status_t dst;
        rlp_destruct_get(&dst);
        s_sd_act = SD_ACT_NONE;
        if (s_sd_from_grace && (dst.grace || dst.locked)) {
            s_sd_mode = SD_MODE_GRACE;
        } else {
            s_sd_from_grace = false;
            s_sd_mode = SD_MODE_MENU;
        }
        ui_open_view(RLP_VIEW_DESTRUCT);
        return true;
    }
    return false;
}

void ui_destruct_update_grace(uint32_t grace_s, bool lock) {
    if (!g_dyn_lbl || !lv_obj_is_valid(g_dyn_lbl)) return;
    char buf[32];
    snprintf(buf, sizeof(buf), "%s in %02lu:%02lu", lock ? "Locking" : "Erasing",
             (unsigned long)(grace_s / 60U), (unsigned long)(grace_s % 60U));
    const char *cur = lv_label_get_text(g_dyn_lbl);
    if (!cur || strcmp(cur, buf) != 0) lv_label_set_text(g_dyn_lbl, buf);
}

static void destruct_err_toast(esp_err_t err) {
    if (err == ESP_ERR_INVALID_ARG) {
        ui_show_toast("Use 6-12 varied digits");
    } else if (err == ESP_ERR_INVALID_CRC) {
        ui_show_toast("Wrong code");
    } else if (err == ESP_ERR_INVALID_STATE) {
        rlp_destruct_status_t dst;
        rlp_destruct_get(&dst);
        if (dst.locked_s > 0U) {
            char msg[32];
            snprintf(msg, sizeof(msg), "Wait %lu s", (unsigned long)dst.locked_s);
            ui_show_toast(msg);
        } else {
            ui_show_toast("Not allowed now");
        }
    } else if (err == ESP_ERR_NOT_FOUND) {
        ui_show_toast("No code set");
    } else if (err == ESP_ERR_NOT_ALLOWED) {
        ui_show_toast("Not allowed");
    } else {
        ui_show_toast("Failed");
    }
}

static void on_sd_kb_cancel(lv_event_t *e) {
    (void)e;
    if (!ui_destruct_handle_back() && g_kb) {
        lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_sd_set_first(lv_event_t *e) {
    (void)e;
    if (!g_ta_a) return;
    const char *code = lv_textarea_get_text(g_ta_a);
    if (!rlp_dead_code_ok(code)) {
        lv_textarea_set_text(g_ta_a, "");
        ui_show_toast("Use 6-12 varied digits");
        return;
    }
    snprintf(s_sd_first, sizeof(s_sd_first), "%s", code);
    lv_textarea_set_text(g_ta_a, "");
    s_sd_mode = SD_MODE_SET_CONFIRM;
    ui_open_view(RLP_VIEW_DESTRUCT);
}

static void on_sd_set_confirm(lv_event_t *e) {
    (void)e;
    if (!g_ta_a) return;
    const char *code = lv_textarea_get_text(g_ta_a);
    bool match = (strcmp(code, s_sd_first) == 0);
    esp_err_t err = match ? rlp_destruct_set_code(code) : ESP_FAIL;
    lv_textarea_set_text(g_ta_a, "");
    memset(s_sd_first, 0, sizeof(s_sd_first));
    s_sd_mode = SD_MODE_MENU;
    if (!match) {
        ui_show_toast("Codes do not match");
    } else if (err == ESP_OK) {
        ui_show_toast("Code saved");
    } else {
        destruct_err_toast(err);
    }
    ui_open_view(RLP_VIEW_DESTRUCT);
}

static void sd_apply(const char *code);

/* Asks for the code, but not again shortly after the right one. */
static void open_sd_prompt(sd_act_t act) {
    s_sd_act = act;
    s_sd_from_grace = false;
    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    if (dst.owner && act != SD_ACT_FIRE && act != SD_ACT_CLEAR && act != SD_ACT_UNLOCK) {
        sd_apply(NULL);
        return;
    }
    s_sd_mode = SD_MODE_CODE_PROMPT;
    ui_open_view(RLP_VIEW_DESTRUCT);
}

static void on_sd_remote_tap(lv_event_t *e)  { (void)e; open_sd_prompt(SD_ACT_REMOTE); }
static void on_sd_decoy_tap(lv_event_t *e)   { (void)e; open_sd_prompt(SD_ACT_DECOY); }
static void on_sd_card_tap(lv_event_t *e)    { (void)e; open_sd_prompt(SD_ACT_CARD); }
static void on_sd_disable_tap(lv_event_t *e) { (void)e; open_sd_prompt(SD_ACT_DISABLE); }
static void on_sd_dead_lock_tap(lv_event_t *e) { (void)e; open_sd_prompt(SD_ACT_DEAD_LOCK); }
static void on_sd_lock_start_tap(lv_event_t *e) { (void)e; open_sd_prompt(SD_ACT_LOCK_START); }
static void on_sd_lock_sleep_tap(lv_event_t *e) { (void)e; open_sd_prompt(SD_ACT_LOCK_SLEEP); }
static void on_sd_lock_tap(lv_event_t *e) {
    if (!ui_confirm_tap(e, ui_pal().surface, ui_pal().text, "Tap again", "Only your code opens it")) return;
    if (rlp_destruct_lock() != ESP_OK) ui_show_toast("Locked, but not saved");
    ui_open_view(RLP_VIEW_DESTRUCT);
}
static void on_sd_checkin_tap(lv_event_t *e) { (void)e; open_sd_prompt(SD_ACT_CHECKIN); }
static void on_sd_clear_tap(lv_event_t *e)   { (void)e; open_sd_prompt(SD_ACT_CLEAR); }

static void on_sd_days_tap(lv_event_t *e) {
    (void)e;
    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    size_t idx = 0U;
    for (size_t i = 0U; i < sizeof(k_dead_days) / sizeof(k_dead_days[0]); ++i) {
        if (k_dead_days[i] == dst.days) { idx = i; break; }
    }
    s_sd_next_days = k_dead_days[(idx + 1U) % (sizeof(k_dead_days) / sizeof(k_dead_days[0]))];
    open_sd_prompt(SD_ACT_DAYS);
}

static const char *erase_note(void) {
    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    if (dst.disable) return dst.card ? "Erases all, then needs USB" : "Erases board, then needs USB";
    return dst.card ? "Erases board and all of SD card" : "Erases board and SD card apps";
}

static void on_sd_fire_tap(lv_event_t *e) {
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again",
                        erase_note())) return;
    open_sd_prompt(SD_ACT_FIRE);
}

static void on_sd_grace_enter(lv_event_t *e) {
    (void)e;
    s_sd_from_grace = true;
    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    s_sd_act = dst.locked ? SD_ACT_UNLOCK : SD_ACT_CHECKIN; /* Unlocking also checks in */
    s_sd_mode = SD_MODE_CODE_PROMPT;
    ui_open_view(RLP_VIEW_DESTRUCT);
}

static void on_sd_pg_prev(lv_event_t *e) { (void)e; if (s_sd_pg > 0U) s_sd_pg--; ui_open_view(RLP_VIEW_DESTRUCT); }
static void on_sd_pg_next(lv_event_t *e) { (void)e; if (s_sd_pg + 1U < SD_PAGES) s_sd_pg++; ui_open_view(RLP_VIEW_DESTRUCT); }

static void sd_apply(const char *code) {
    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    rlp_destruct_cfg_t cfg = {
        .remote = dst.remote, .decoy = dst.decoy, .card = dst.card, .disable = dst.disable,
        .dead_lock = dst.dead_lock, .lock_start = dst.lock_start,
        .lock_sleep = dst.lock_sleep, .days = dst.days,
    };
    esp_err_t err = ESP_FAIL;
    const char *ok_msg = "Saved";
    char days_msg[32];
    switch (s_sd_act) {
        case SD_ACT_REMOTE:
            cfg.remote = !dst.remote;
            err = rlp_destruct_config(code, &cfg);
            ok_msg = !dst.remote ? "Web erase on" : "Web erase off";
            break;
        case SD_ACT_DECOY:
            cfg.decoy = !dst.decoy;
            err = rlp_destruct_config(code, &cfg);
            ok_msg = !dst.decoy ? "Red herring on" : "Red herring off";
            break;
        case SD_ACT_CARD:
            cfg.card = !dst.card;
            err = rlp_destruct_config(code, &cfg);
            ok_msg = !dst.card ? "Whole card: On" : "Whole card: Off";
            break;
        case SD_ACT_DAYS:
            cfg.days = s_sd_next_days;
            err = rlp_destruct_config(code, &cfg);
            snprintf(days_msg, sizeof(days_msg), "Check in every %u %s", (unsigned)s_sd_next_days,
                     s_sd_next_days == 1U ? "day" : "days");
            ok_msg = s_sd_next_days ? days_msg : "Switch off";
            break;
        case SD_ACT_DISABLE:
            cfg.disable = !dst.disable;
            err = rlp_destruct_config(code, &cfg);
            ok_msg = cfg.disable ? "Disable: On" : "Disable: Off";
            break;
        case SD_ACT_DEAD_LOCK:
            cfg.dead_lock = !dst.dead_lock;
            err = rlp_destruct_config(code, &cfg);
            ok_msg = cfg.dead_lock ? "Time up: Lock" : "Time up: Erase";
            break;
        case SD_ACT_LOCK_START:
            cfg.lock_start = !dst.lock_start;
            err = rlp_destruct_config(code, &cfg);
            ok_msg = cfg.lock_start ? "Locks at every start" : "Starts unlocked";
            /* A RESET that goes back to the app would go around the lock */
            if (err == ESP_OK && cfg.lock_start && rlp_update_get_reset_mode() == RLP_RESET_STAY &&
                rlp_update_set_reset_mode(RLP_RESET_HOME) != ESP_OK) ok_msg = "Saved, but RESET stays in app";
            break;
        case SD_ACT_LOCK_SLEEP:
            cfg.lock_sleep = !dst.lock_sleep;
            err = rlp_destruct_config(code, &cfg);
            ok_msg = !cfg.lock_sleep ? "Screen lock off"
                   : rlp_cfg_get()->sleep_timeout_s ? "Locks when the display goes dark" : "On. Set a sleep time too";
            break;
        case SD_ACT_UNLOCK:
            err = rlp_destruct_unlock(code, true);
            ok_msg = "Unlocked";
            break;
        case SD_ACT_CHECKIN:
            err = rlp_destruct_check_in(code);
            ok_msg = "Checked in";
            break;
        case SD_ACT_FIRE:
            err = rlp_destruct_fire(code, false);
            ok_msg = "Erasing in 1 s";
            break;
        case SD_ACT_CLEAR:
            err = rlp_destruct_clear(code);
            ok_msg = "Code removed";
            break;
        default:
            break;
    }
    if (g_ta_a) lv_textarea_set_text(g_ta_a, "");
    if (!code && err == ESP_ERR_NOT_ALLOWED) { /* The time ran out just now: ask */
        s_sd_mode = SD_MODE_CODE_PROMPT;
        ui_open_view(RLP_VIEW_DESTRUCT);
        return;
    }
    if (err == ESP_OK) {
        bool was_grace = s_sd_from_grace;
        s_sd_act = SD_ACT_NONE;
        s_sd_from_grace = false;
        s_sd_mode = SD_MODE_MENU;
        ui_show_toast(ok_msg);
        ui_open_view(was_grace ? ui_home_view() : RLP_VIEW_DESTRUCT);
    } else {
        destruct_err_toast(err);
    }
}

static void on_sd_code_submit(lv_event_t *e) {
    (void)e;
    if (g_ta_a) sd_apply(lv_textarea_get_text(g_ta_a));
}

void ui_render_destruct(void) {
    ui_palette_t p = ui_pal();
    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);

    if (s_sd_mode == SD_MODE_GRACE || ((dst.grace || dst.locked) && !ui_destruct_in_cover())) {
        ui_destruct_enter_cover();
        ui_clear_refs();
        lv_obj_t *scr = lv_scr_act();
        lv_obj_clean(scr);
        lv_obj_set_style_bg_color(scr, lv_color_hex(p.bg), 0);
        lv_obj_set_style_pad_all(scr, 0, 0);
        lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

        lv_coord_t sw = ui_disp_w();
        lv_coord_t sh = ui_disp_h();
        lv_obj_t *t = ui_label(scr, 0, 0, sw - 16, &lv_font_montserrat_20, p.text,
                               dst.grace ? (dst.dead_lock ? "Lock" : "Self-destruct") : "Locked");
        lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(t, LV_ALIGN_CENTER, 0, -64);

        const bool clock = !dst.grace && dst.clock_set;
        if (clock) {
            lv_obj_align(t, LV_ALIGN_CENTER, 0, -100);
            g_dyn_lbl = ui_label(scr, 0, 0, RLP_CLOCK_ART_COLS * 8, &lv_font_unscii_8, p.accent, "");
            lv_obj_set_style_text_line_space(g_dyn_lbl, 0, 0);
            lv_obj_align(g_dyn_lbl, LV_ALIGN_TOP_MID, 0, sh / 2 - 80);
            g_dyn_sub = ui_label(scr, 0, 0, sw - 16, &lv_font_montserrat_14, p.text, "");
            lv_obj_set_style_text_align(g_dyn_sub, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_align(g_dyn_sub, LV_ALIGN_TOP_MID, 0, sh / 2 - 16);
            clock_update();
        }
        lv_obj_t *big_l = ui_label(scr, 0, 0, sw - 16, &lv_font_montserrat_20, p.accent, dst.grace || clock ? "" : "(-)");
        lv_obj_set_style_text_align(big_l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(big_l, LV_ALIGN_CENTER, 0, -28);
        if (dst.grace) {
            g_dyn_lbl = big_l;
            ui_destruct_update_grace(dst.grace_s, dst.dead_lock);
        }

        lv_obj_t *s = ui_label(scr, 0, 0, sw - 32, UI_FONT_S, p.muted,
                               !dst.grace ? "This board can only be used with the code of its owner."
                               : dst.dead_lock ? "Nobody checked in. The board will lock. Nothing is erased."
                               : dst.card ? "Erases settings, Wi-Fi, keys, the app, its data and everything on the SD card."
                                        : "Erases settings, Wi-Fi, keys, the app, its data and OverSeer's folders on the SD card.");
        lv_label_set_long_mode(s, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_align(s, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(s, LV_ALIGN_CENTER, 0, clock ? 24 : 8);

        if (dst.grace) ui_btn_danger(scr, (sw - 180) / 2, sh - 68, 180, 48, "Enter code", on_sd_grace_enter, NULL);
        else ui_btn_accent(scr, (sw - 180) / 2, sh - 68, 180, 48, "Enter code", on_sd_grace_enter, NULL);
        return;
    }

    lv_coord_t cw, ch;
    bool big = ui_is_big();
    lv_coord_t ih = 36;

    if (!dst.code_set) {
        if (s_sd_mode == SD_MODE_SET_CONFIRM) {
            lv_obj_t *body = ui_frame("Confirm code", RLP_VIEW_DESTRUCT, true, &cw, &ch);
            ui_label(body, 0, 4, cw, UI_FONT_S, p.muted,
                     "Enter the code again to confirm.");
            g_ta_a = ui_input(body, 0, 26, cw - 70, ih, "6-12 digits", "", true);
            lv_textarea_set_password_mode(g_ta_a, true);
            lv_textarea_set_max_length(g_ta_a, RLP_DEAD_CODE_MAX);
            lv_textarea_set_accepted_chars(g_ta_a, "0123456789");
            ui_btn_accent(body, cw - 64, 26, 64, ih, "Save", on_sd_set_confirm, NULL);
            g_kb = ui_attach_kb(true, on_sd_set_confirm, on_sd_kb_cancel);
            lv_keyboard_set_textarea(g_kb, g_ta_a);
            return;
        }
        s_sd_mode = SD_MODE_MENU;
        lv_obj_t *body = ui_frame(ui_is_tall() ? "Lock / erase" : "Lock, self-destruct", RLP_VIEW_GROUP, true, &cw, &ch);
        lv_obj_t *info = ui_label(body, 0, big ? 1 : 2, cw, UI_FONT_S, p.muted,
                                  "One code locks the board, opens it and erases it. It is never shown. Keep it: without it only USB helps.");
        lv_label_set_long_mode(info, LV_LABEL_LONG_WRAP);
        lv_coord_t iy = (big ? 33 : 35) + (ui_is_tall() ? 14 : 0);
        g_ta_a = ui_input(body, 0, iy, cw - 70, ih, "6-12 digits", "", true);
        lv_textarea_set_password_mode(g_ta_a, true);
        lv_textarea_set_max_length(g_ta_a, RLP_DEAD_CODE_MAX);
        lv_textarea_set_accepted_chars(g_ta_a, "0123456789");
        ui_btn_accent(body, cw - 64, iy, 64, ih, "Save", on_sd_set_first, NULL);
        g_kb = ui_attach_kb(true, on_sd_set_first, ui_on_kb_done);
        lv_keyboard_set_textarea(g_kb, g_ta_a);
        return;
    }

    if (s_sd_mode == SD_MODE_CODE_PROMPT) {
        const char *title = "Enter code";
        const char *sub = "Enter your code.";
        const char *btn_txt = "OK";
        bool danger = false;
        switch (s_sd_act) {
            case SD_ACT_REMOTE:
                title = !dst.remote ? "Web erase: On" : "Web erase: Off";
                sub = !dst.remote ? "Allows web page to erase with the code."
                                  : "Stops web page from erasing.";
                break;
            case SD_ACT_DECOY:
                title = !dst.decoy ? "Red herring: On" : "Red herring: Off";
                sub = "While erasing, the screen shows an update.";
                break;
            case SD_ACT_CARD:
                title = !dst.card ? "Whole card: On" : "Whole card: Off";
                sub = !dst.card ? "Will also erase photos and all other files."
                                : "Only OverSeer's folders will be erased.";
                break;
            case SD_ACT_DAYS:
                if (s_sd_next_days == 0U) {
                    snprintf(g_ui_fmt, sizeof(g_ui_fmt), "Switch: Off");
                } else {
                    snprintf(g_ui_fmt, sizeof(g_ui_fmt), "Switch: %u %s",
                             (unsigned)s_sd_next_days, s_sd_next_days == 1U ? "day" : "days");
                }
                title = g_ui_fmt;
                sub = "Enter code to save (also checks in).";
                break;
            case SD_ACT_DISABLE:
                title = !dst.disable ? "Disable: On" : "Disable: Off";
                sub = !dst.disable ? "After erasing, only a USB flash revives it."
                                   : "After erasing, OverSeer starts empty.";
                break;
            case SD_ACT_DEAD_LOCK:
                title = !dst.dead_lock ? "Time up: Lock" : "Time up: Erase";
                sub = !dst.dead_lock ? "Without a check-in the board locks." : "Without a check-in the board erases itself.";
                break;
            case SD_ACT_LOCK_START:
                title = !dst.lock_start ? "Lock at start: On" : "Lock at start: Off";
                sub = !dst.lock_start ? "Every start of OverSeer asks for the code." : "OverSeer starts without the code.";
                break;
            case SD_ACT_LOCK_SLEEP:
                title = !dst.lock_sleep ? "Screen lock: On" : "Screen lock: Off";
                sub = !dst.lock_sleep ? "A dark display asks for the code." : "A touch wakes the display, without the code.";
                break;
            case SD_ACT_UNLOCK:
                title = "Unlock";
                sub = "Enter the code of the owner.";
                break;
            case SD_ACT_CHECKIN:
                title = "Check in";
                sub = "Enter your code to reset the timer.";
                break;
            case SD_ACT_FIRE:
                title = "Erase now";
                sub = dst.disable ? (dst.card ? "Erases all. Then only USB revives it." : "Erases it. Then only USB revives it.")
                    : dst.card ? "Erases the board and all of the SD card."
                               : "Erases the board, and apps on the SD card.";
                btn_txt = "Erase";
                danger = true;
                break;
            case SD_ACT_CLEAR:
                title = "Remove code";
                sub = "Turns everything off and forgets the code.";
                break;
            default:
                break;
        }
        lv_obj_t *body = ui_frame(title, RLP_VIEW_DESTRUCT, true, &cw, &ch);
        char lock_buf[32];
        if (dst.locked_s > 0U) {
            snprintf(lock_buf, sizeof(lock_buf), "Locked: wait %lu s", (unsigned long)dst.locked_s);
            sub = lock_buf;
        }
        ui_note(ui_label(body, 0, 4, cw, UI_FONT_S,
                         dst.locked_s > 0U ? p.accent : p.muted, sub));
        const lv_coord_t iy = ui_is_tall() ? 38 : 24;
        g_ta_a = ui_input(body, 0, iy, cw - 74, ih, "Code", "", true);
        lv_textarea_set_password_mode(g_ta_a, true);
        lv_textarea_set_max_length(g_ta_a, RLP_DEAD_CODE_MAX);
        lv_textarea_set_accepted_chars(g_ta_a, "0123456789");
        if (danger) ui_btn_danger(body, cw - 68, iy, 68, ih, btn_txt, on_sd_code_submit, NULL);
        else ui_btn_accent(body, cw - 68, iy, 68, ih, btn_txt, on_sd_code_submit, NULL);
        g_kb = ui_attach_kb(true, on_sd_code_submit, on_sd_kb_cancel);
        lv_keyboard_set_textarea(g_kb, g_ta_a);
        return;
    }

    s_sd_mode = SD_MODE_MENU;
    lv_obj_t *body = ui_frame(ui_is_tall() ? "Lock / erase" : "Lock, self-destruct", RLP_VIEW_GROUP, true, &cw, &ch);

    char st_line[48];
    if (dst.locked_s > 0U) {
        snprintf(st_line, sizeof(st_line), "Locked: wait %lu s", (unsigned long)dst.locked_s);
    } else if (dst.days > 0U) {
        char lbuf[32];
        ui_destruct_fmt_left(lbuf, sizeof(lbuf), dst.left_min);
        snprintf(st_line, sizeof(st_line), "Check in: %s", lbuf);
    } else {
        snprintf(st_line, sizeof(st_line), "Code set. No time limit.");
    }
    ui_one_line(ui_label(body, 0, 2, cw, UI_FONT_S,
                         (dst.warn || dst.locked_s > 0U) ? p.accent : p.text, st_line),
                UI_FONT_S);
    if (!dst.clock_set) {
        ui_note(ui_label(body, 0, 17, cw, UI_FONT_S, p.muted,
                         "Clock not set: only time switched on counts"));
    }

    lv_coord_t rh = 40;
    lv_coord_t gap = big ? 4 : 6;
    lv_coord_t y = (big ? 34 : 36) + (ui_is_tall() ? 14 : 0);
    if (s_sd_pg == 0U) {
        ui_value_row(body, 0, y, cw, rh, "Lock now", "Lock", on_sd_lock_tap, NULL);
        ui_value_row(body, 0, y + rh + gap, cw, rh, "Lock when dark",
                     dst.lock_sleep ? "On" : "Off", on_sd_lock_sleep_tap, NULL);
        ui_note(ui_label(body, 0, y + 2 * rh + gap + 5, cw, UI_FONT_S, p.muted,
                         "Press BOOT briefly: display off."));
    } else if (s_sd_pg == 1U) {
        ui_value_row(body, 0, y, cw, rh, "Lock at every start",
                     dst.lock_start ? "On" : "Off", on_sd_lock_start_tap, NULL);
        lv_obj_t *n = ui_label(body, 0, y + rh + gap, cw, UI_FONT_S, p.muted,
                               "This and Lock now also close the web page. Lock when dark closes only the screen.");
        lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
    } else if (s_sd_pg == 2U) {
        ui_value_row(body, 0, y, cw, rh, "Web page may erase",
                     dst.remote ? "On" : "Off", on_sd_remote_tap, NULL);
        ui_value_row(body, 0, y + rh + gap, cw, rh, "Red herring",
                     dst.decoy ? "On" : "Off", on_sd_decoy_tap, NULL);
        ui_note(ui_label(body, 0, y + 2 * rh + gap + 5, cw, UI_FONT_S, p.muted,
                         "While erasing, the screen shows an update."));
    } else if (s_sd_pg == 3U) {
        ui_value_row(body, 0, y, cw, rh, "Erase whole SD card", dst.card ? "On" : "Off", on_sd_card_tap, NULL);
        lv_obj_t *n = ui_label(body, 0, y + rh + gap, cw, UI_FONT_S, p.muted,
                               dst.card ? "Everything on the card goes, also photos and files of other apps."
                                        : "Only the folders overseer, firmware and launcher go. Files of other apps stay.");
        lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
    } else if (s_sd_pg == 4U) {
        char dbuf[20];
        if (dst.days == 0U) snprintf(dbuf, sizeof(dbuf), "Off");
        else snprintf(dbuf, sizeof(dbuf), "%u %s", (unsigned)dst.days, dst.days == 1U ? "day" : "days");
        ui_value_row(body, 0, y, cw, rh, "Dead man's switch", dbuf, on_sd_days_tap, NULL);
        ui_value_row(body, 0, y + rh + gap, cw, rh, "Check in", "Now", on_sd_checkin_tap, NULL);
    } else if (s_sd_pg == 5U) {
        ui_value_row(body, 0, y, cw, rh, "When time is up", dst.dead_lock ? "Lock" : "Erase", on_sd_dead_lock_tap, NULL);
        ui_value_row(body, 0, y + rh + gap, cw, rh, "Disable after erase", dst.disable ? "On" : "Off", on_sd_disable_tap, NULL);
        ui_note(ui_label(body, 0, y + 2 * rh + gap + 5, cw, UI_FONT_S, p.muted,
                         "Disabled: starts again only after a USB flash."));
    } else {
        ui_btn_danger(body, 0, y, cw, rh, "Erase now", on_sd_fire_tap, NULL);
        ui_value_row(body, 0, y + rh + gap, cw, rh, "Remove code", "Clear", on_sd_clear_tap, NULL);
    }

    ui_pager(body, ch - ui_btn_h() - 4, cw, s_sd_pg, SD_PAGES, on_sd_pg_prev, on_sd_pg_next, NULL, NULL, false);
}

static void on_log_export(lv_event_t *e) { (void)e; rlp_diag_save_snapshot(); ui_show_toast("Saved diag_last.txt"); }
static void on_log_prev(lv_event_t *e) { (void)e; if (s_log_pg > 0U) s_log_pg--; ui_open_view(RLP_VIEW_LOGS); }
static void on_log_next(lv_event_t *e) {
    (void)e;
    size_t n = rlp_log_count();
    uint16_t n_pages = n > 0U ? (uint16_t)((n + 4U) / 5U) : 1U;
    if (s_log_pg + 1U < n_pages) s_log_pg++;
    ui_open_view(RLP_VIEW_LOGS);
}

void ui_render_logs(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Logs", RLP_VIEW_GROUP, true, &cw, &ch);
    lv_coord_t bh = ui_btn_h();
    size_t n = rlp_log_count();
    uint16_t n_pages = n > 0U ? (uint16_t)((n + 4U) / 5U) : 1U;
    if (s_log_pg >= n_pages) s_log_pg = 0;

    lv_obj_t *card = ui_panel(body, 0, 4, cw, ch - bh - 14, &p);
    lv_coord_t ly = 0;
    size_t first = (size_t)s_log_pg * 5U;
    for (size_t i = 0; i < 5U && (first + i) < n; ++i) {
        rlp_log_entry_t e;
        if (rlp_log_get(first + i, &e)) {
            lv_obj_t *l = ui_label(card, 0, ly, cw - 16, UI_FONT_S,
                                   e.level == RLP_LOG_ERR ? p.text : p.muted, "");
            ui_one_line(l, UI_FONT_S);
            ui_set_san_fmt(l, "[%s] %s", e.tag, e.msg);
            ly += 24;
        }
    }
    ui_pager(body, ch - bh - 4, cw, s_log_pg, n_pages, on_log_prev, on_log_next, "Export", on_log_export, false);
}

static void on_crash_delete(lv_event_t *e) {
    (void)e;
    rlp_crash_clear();
    ui_show_toast("Deleted");
    ui_open_view(RLP_VIEW_GROUP);
}

void ui_render_crash(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Last crash", RLP_VIEW_GROUP, true, &cw, &ch);
    const bool has = rlp_crash_has();
    const lv_coord_t bh = ui_btn_h();
    lv_obj_t *card = ui_panel(body, 0, 6, cw, ch - 12 - (has ? bh + UI_GAP : 0), &p);
    lv_obj_add_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(card, LV_DIR_VER);
    char *t = malloc(RLP_CRASH_TEXT_MAX);
    lv_obj_t *l = ui_label(card, 0, 0, cw - 16, UI_FONT_S, p.text, "No crash noted.");
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    if (t && rlp_crash_read(t, RLP_CRASH_TEXT_MAX) > 0U) lv_label_set_text(l, t);
    free(t);
    if (has) ui_btn_surface(body, 0, ch - bh - 4, cw, bh, "Delete", on_crash_delete, NULL);
}

void ui_render_sys_info(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("System info", RLP_VIEW_GROUP, true, &cw, &ch);
    lv_obj_t *card = ui_panel(body, 0, 6, cw, ch - 12, &p);
    g_dyn_lbl = ui_label(card, 0, 0, cw - 16, UI_FONT_S, p.text, "");
    lv_label_set_long_mode(g_dyn_lbl, LV_LABEL_LONG_WRAP);
    ui_cfg_update_live();
}

static void on_pin_save(lv_event_t *e) {
    (void)e;
    if (!g_ta_a) return;
    if (rlp_sec_set_web_pin(lv_textarea_get_text(g_ta_a)) == ESP_OK) {
        lv_textarea_set_text(g_ta_a, "");
        rlp_web_reload_pin();
        ui_show_toast("PIN saved");
        g_refresh_view = true;
    } else {
        ui_show_toast("PIN must be 6-12 digits");
    }
}
static void on_pin_random(lv_event_t *e) {
    (void)e;
    rlp_sec_clear_web_pin();
    rlp_web_reload_pin();
    ui_show_toast("Random PIN active");
    g_refresh_view = true;
}

void ui_render_pin(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Web PIN", RLP_VIEW_GROUP, true, &cw, &ch);
    lv_coord_t bh = ui_btn_h();
    char cur[40];
    snprintf(cur, sizeof(cur), "Active: %s (%s)", rlp_web_get_admin_pin(),
             rlp_web_is_custom_pin() ? "Custom" : "Random");
    ui_label(body, 0, 4, cw, UI_FONT_S, p.muted, cur);

    g_ta_a = ui_input(body, 0, 22, cw - 134, bh, "6-12 digits", "", true);
    lv_textarea_set_max_length(g_ta_a, RLP_WEB_PIN_MAX);
    lv_textarea_set_accepted_chars(g_ta_a, "0123456789");
    ui_btn_accent(body, cw - 128, 22, 60, bh, "Save", on_pin_save, NULL);
    ui_btn_surface(body, cw - 62, 22, 62, bh, "Rand", on_pin_random, NULL);

    g_kb = ui_attach_kb(true, on_pin_save, ui_on_kb_done);
    lv_keyboard_set_textarea(g_kb, g_ta_a);
}

static void on_repo_save(lv_event_t *e) {
    (void)e;
    if (g_kb) lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    rlp_config_t *cfg = rlp_cfg_get();
    if (g_ta_a) snprintf(cfg->repo_owner, sizeof(cfg->repo_owner), "%s", lv_textarea_get_text(g_ta_a));
    if (g_ta_b) snprintf(cfg->repo_name, sizeof(cfg->repo_name), "%s", lv_textarea_get_text(g_ta_b));
    if (g_ta_c) snprintf(cfg->repo_branch, sizeof(cfg->repo_branch), "%s", lv_textarea_get_text(g_ta_c));
    if (g_ta_d && lv_textarea_get_text(g_ta_d)[0] != '\0') rlp_sec_set_github_token(lv_textarea_get_text(g_ta_d));
    rlp_cfg_save();
    ui_show_toast("Source saved");
}
static void on_repo_clear_pat(lv_event_t *e) {
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Sure?", "Clears token")) return;
    rlp_sec_clear_github_token();
    ui_show_toast("Token cleared");
    g_refresh_view = true;
}

void ui_render_repo(void) {
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Update source", RLP_VIEW_GROUP, true, &cw, &ch);
    const rlp_config_t *cfg = rlp_cfg_get();
    lv_coord_t bh = ui_btn_h();
    lv_coord_t hw = (cw - UI_GAP) / 2;

    g_ta_a = ui_input(body, 0, 4, hw, bh, "Owner", cfg->repo_owner, false);
    g_ta_b = ui_input(body, hw + UI_GAP, 4, hw, bh, "Repo", cfg->repo_name, false);
    lv_coord_t y2 = 4 + bh + UI_GAP;
    g_ta_c = ui_input(body, 0, y2, 92, bh, "Branch", cfg->repo_branch, false);
    g_ta_d = ui_input(body, 98, y2, cw - 98, bh,
                      rlp_sec_has_github_token() ? "Token set" : "Token (opt)", "", true);

    lv_coord_t by = ch - bh - 4;
    lv_coord_t bw = (cw - 2 * UI_GAP) / 3;
    ui_btn_accent(body, 0, by, bw, bh, "Save", on_repo_save, NULL);
    ui_btn_surface(body, bw + UI_GAP, by, bw, bh, "Test", on_gh_test, NULL);
    ui_btn_danger(body, 2 * (bw + UI_GAP), by, bw, bh, ui_is_tall() ? "No token" : "Clear token", on_repo_clear_pat, NULL);

    g_kb = ui_attach_kb(false, NULL, NULL);
    lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
}

void ui_render_flash_layout(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Flash layout", RLP_VIEW_GROUP, true, &cw, &ch);
    lv_obj_t *card = ui_panel(body, 0, 6, cw, ch - 12, &p);

    g_ui_fmt[0] = '\0';
    size_t pos = 0;
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, NULL);
    while (it != NULL && pos < sizeof(g_ui_fmt) - 1U) {
        const esp_partition_t *pt = esp_partition_get(it);
        int wrote = snprintf(g_ui_fmt + pos, sizeof(g_ui_fmt) - pos,
                             "%s%s 0x%06lX %luK",
                             pos ? "\n" : "", pt->label,
                             (unsigned long)pt->address, (unsigned long)(pt->size / 1024U));
        if (wrote > 0) {
            size_t adv = (size_t)wrote;
            pos = (pos + adv < sizeof(g_ui_fmt)) ? (pos + adv) : (sizeof(g_ui_fmt) - 1U);
        }
        it = esp_partition_next(it);
    }
    if (it) esp_partition_iterator_release(it);

    lv_obj_t *l = ui_label(card, 0, 0, cw - 16, UI_FONT_S, p.muted, g_ui_fmt);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
}

static void on_cfg_backup(lv_event_t *e)  { (void)e; ui_show_toast(rlp_cfg_backup_to_storage() == ESP_OK ? "Backup saved" : "Backup failed"); }
static void on_cfg_restore(lv_event_t *e) {
    (void)e;
    esp_err_t err = rlp_cfg_restore_from_storage();
    if (err == ESP_OK) {
        ui_apply_display_cfg();
        lv_obj_invalidate(lv_scr_act());
        g_refresh_view = true;
    }
    ui_show_toast(err == ESP_OK ? "Settings restored" : "No backup found");
}

void ui_render_cfg_backup(void) {
    ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Backup", RLP_VIEW_GROUP, true, &cw, &ch);
    lv_coord_t bh = ui_btn_h();
    const lv_coord_t hw = (cw - UI_GAP) / 2;
    ui_btn_accent(body, 0, 6, cw, bh, "Back up all to SD card", ui_vault_backup, NULL);
    ui_btn_surface(body, 0, 12 + bh, cw, bh, "Restore all from SD card", ui_vault_restore, NULL);
    ui_btn_surface(body, 0, 18 + 2 * bh, hw, bh, "Quick save", on_cfg_backup, NULL);
    ui_btn_surface(body, hw + UI_GAP, 18 + 2 * bh, hw, bh, "Quick restore", on_cfg_restore, NULL);
    lv_obj_t *note = ui_label(body, 0, 24 + 3 * bh, cw, UI_FONT_S, p.muted,
                              "All: also Wi-Fi and keys, encrypted. Quick: no Wi-Fi.");
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
}

/* =========================================================================
 * LIVE TEXT UPDATES (called slowly from app_ui.c tick)
 * ========================================================================= */
void ui_cfg_update_live(void) {
    if (g_view == RLP_VIEW_CLOCK && g_dyn_lbl && g_dyn_sub) clock_update();
    if (g_view == RLP_VIEW_SELFTEST && g_dyn_lbl) selftest_update();
    if (g_view == RLP_VIEW_GROUP && s_group == UI_GROUP_REMOTE) { /* The states change by themselves */
        static uint16_t s_seen;
        rlp_vpn_status_t v;
        rlp_vpn_get(&v);
        const uint16_t is = (uint16_t)((unsigned)rlp_relay_state() << 8 | (unsigned)v.state);
        if (is != s_seen) g_refresh_view = true;
        s_seen = is;
    }
    if (g_view == RLP_VIEW_DESTRUCT && s_sd_mode == SD_MODE_GRACE) {
        rlp_destruct_status_t dst;
        rlp_destruct_get(&dst);
        if (g_dyn_lbl && g_dyn_sub) clock_update();
        else if (!dst.grace && dst.clock_set) ui_open_view(RLP_VIEW_DESTRUCT); /* The time has just arrived */
    }
    if (g_view == RLP_VIEW_SYS_INFO && g_dyn_lbl) {
        rlp_diag_refresh_metrics();
        const rlp_hw_info_t *hw = rlp_hw_get_info();
        const rlp_fw_meta_t *fw = rlp_update_get_meta();
        const rlp_diag_report_t *rep = rlp_diag_get_report();
        const rlp_ota_status_t *ota = rlp_update_get_status();
        const rlp_boot_state_t *bs = rlp_sys_boot_state_get();
        const rlp_ota_txn_t *txn = rlp_txn_get();
        char lcd[32], health[16], last[24];
        rlp_lcd_boost_str(lcd, sizeof(lcd));
        ui_set_san_fmt(g_dyn_lbl,
            "%s r%u.%u  [%s]\n"
            "v%s (%s)  Slot: %s (%u%%)\n"
            "Heap: %luK (min %luK)\n"
            "Boot #%lu  Fails: %lu\n"
            "Last update: %s\n"
            "Flash: %s\n"
            "Display: %s",
            hw->chip_model, (unsigned)(hw->chip_revision / 100U), (unsigned)(hw->chip_revision % 100U),
            rlp_plain_code(health, sizeof(health), rlp_diag_health_str(rep->overall), true),
            fw->version, rlp_build_commit(), ota->active_slot, (unsigned)ota->active_used_pct,
            (unsigned long)(rep->free_heap_bytes / 1024U),
            (unsigned long)(rep->min_heap_bytes / 1024U),
            (unsigned long)bs->boot_count, (unsigned long)bs->consecutive_fails,
            rlp_plain_code(last, sizeof(last), rlp_txn_state_str(txn->state), true),
            rlp_flash_boost_str(), lcd);
    } else if (g_view == RLP_VIEW_WEB_ACCESS && g_dyn_lbl && g_dyn_sub) {
        rlp_net_status_t ns;
        rlp_net_get_status(&ns);
        char hssid[33], hpass[RLP_AP_PASS_MAX + 1], hip[16];
        bool hs = rlp_net_hotspot_info(hssid, hpass, hip);
        if (!rlp_cfg_get()->web_ui_enabled) {
            ui_set_san(g_dyn_lbl, "Web access is off.");
            ui_set_san(g_dyn_sub, "Turn on Wi-Fi or Hotspot above.");
            if (g_dyn_sub2) ui_set_san(g_dyn_sub2, "");
        } else if (hs) {
            ui_set_san_fmt(g_dyn_lbl, "https://%s/\nPIN: %s", hip, rlp_web_get_admin_pin());
            ui_set_san_fmt(g_dyn_sub, "Hotspot: %s", hssid);
            if (g_dyn_sub2) {
                /* The label would cut a long password after "Password:" */
                const bool fits = lv_txt_get_width(hpass, strlen(hpass), UI_FONT_S, 0, LV_TEXT_FLAG_NONE) <
                                  lv_obj_get_width(g_dyn_sub2) - 70;
                ui_set_san_fmt(g_dyn_sub2, "Password: %s", fits ? hpass : "Long, see Edit");
            }
            memset(hpass, 0, sizeof(hpass));
        } else if (ns.connected && rlp_web_is_running()) {
            ui_set_san_fmt(g_dyn_lbl, "https://%s/\nPIN: %s", ns.ip, rlp_web_get_admin_pin());
            ui_set_san(g_dyn_sub, "Open this address in a browser.");
            if (g_dyn_sub2) ui_set_san(g_dyn_sub2, "");
        } else {
            ui_set_san(g_dyn_lbl, "Waiting for Wi-Fi...");
            ui_set_san(g_dyn_sub, "Connect Wi-Fi or pick Hotspot.");
            if (g_dyn_sub2) ui_set_san(g_dyn_sub2, "");
        }
        if (g_dyn_extra) {
            char fp[RLP_TLS_FP_SHORT_STR_LEN] = {0};
            if (rlp_web_tls_get_fp_short(fp)) ui_set_san_fmt(g_dyn_extra, "Cert: %s", fp);
            else ui_set_san(g_dyn_extra, "Cert: Loading...");
        }
    } else if (g_view == RLP_VIEW_WIFI && g_dyn_lbl) {
        rlp_net_status_t ns;
        rlp_net_get_status(&ns);
        ui_set_san(g_dyn_lbl, ns.connected ? ns.ip
                   : ns.scanning ? "Scanning..."
                   : ns.last_error[0] ? ns.last_error
                   : "Offline. Tap Scan.");
    }
}
