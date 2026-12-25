/* Find files: projects on GitHub and what lies in them, straight to the SD card. See github_manager/find.h. */
#include <stdio.h>
#include <string.h>
#include "app_manager/app_download_logic.h"
#include "github_manager/find.h"
#include "network_manager/network_manager.h"
#include "ui_priv.h"

typedef enum { ASK = 0, PROJECTS, FILES } step_t;

static step_t           s_step;
static bool             s_direct;     /* The project was typed: back leads to the field */
static char             s_words[100];
static rlp_find_kind_t  s_kind = RLP_FIND_ALL;
static char             s_repo[80];
static uint8_t          s_pg;         /* In the list that is loaded */
static uint8_t          s_far;        /* Lists before this one */
static uint8_t          s_old_pg, s_old_far; /* Of the projects, while files are shown */
static rlp_find_state_t s_shown;

static void open_page(void) { ui_open_view(RLP_VIEW_FIND); }

static void load(void) {
    esp_err_t err;
    if (s_step == PROJECTS) err = rlp_find_projects(s_words, s_kind, (uint8_t)(s_far + 1U));
    else err = rlp_find_files(s_repo, s_kind, (uint16_t)(s_far * RLP_FIND_FILES));
    if (err == ESP_ERR_INVALID_STATE) ui_show_toast("Connect Wi-Fi first");
    else if (err == ESP_ERR_INVALID_SIZE) ui_show_toast("Too long");
    else if (err != ESP_OK) ui_show_toast("Not enough memory");
}

static void go(step_t step) {
    s_step = step;
    s_pg = s_far = 0;
    if (step != ASK) load();
    open_page();
}

static void toast_save(esp_err_t err) {
    ui_show_toast(err == ESP_OK ? "Downloading in the background"
                  : err == ESP_ERR_INVALID_STATE ? "Already on its way"
                  : err == ESP_ERR_NOT_FOUND ? "No SD card found"
                  : err == ESP_ERR_NO_MEM ? "The download list is full"
                  : err == ESP_ERR_INVALID_SIZE ? "This address is too long" : "This file type is not possible");
    ui_update_hdr_wifi();
}

static void take_field(void) {
    if (g_ta_a) snprintf(s_words, sizeof(s_words), "%s", lv_textarea_get_text(g_ta_a));
}

static void on_go(lv_event_t *e) {
    (void)e;
    take_field();
    size_t n = strlen(s_words);
    while (n > 0U && s_words[n - 1U] == ' ') s_words[--n] = '\0';
    if (n == 0U) return ui_show_toast("Type a word first");
    s_direct = rlp_find_is_project(s_words, s_repo, sizeof(s_repo));
    if (s_direct) return go(FILES);
    if (strncmp(s_words, "http", 4) == 0 && strstr(s_words, "://")) { /* One file, from any site */
        const esp_err_t err = rlp_find_save(s_words);
        return toast_save(err);
    }
    go(PROJECTS);
}

static void on_kind(lv_event_t *e) {
    (void)e;
    if (s_step == ASK) take_field();
    s_kind = (rlp_find_kind_t)((s_kind + 1) % RLP_FIND_KINDS);
    if (s_step == ASK) open_page();
    else go(s_step);
}

static void on_project(lv_event_t *e) {
    rlp_find_repo_t r;
    if (!rlp_find_get_project((uint16_t)(uintptr_t)lv_event_get_user_data(e), &r)) return;
    snprintf(s_repo, sizeof(s_repo), "%s", r.name);
    s_direct = false;
    s_old_pg = s_pg;
    s_old_far = s_far;
    go(FILES);
}

static void on_file(lv_event_t *e) {
    rlp_find_file_t f;
    char url[RLP_FIND_URL];
    if (!rlp_find_get_file((uint16_t)(uintptr_t)lv_event_get_user_data(e), &f)) return;
    toast_save(rlp_find_file_url(s_repo, &f, url, sizeof(url)) ? rlp_find_save(url) : ESP_ERR_INVALID_SIZE);
}

static void on_whole(lv_event_t *e) {
    (void)e;
    toast_save(rlp_find_save_project(s_repo));
}

static void on_retry(lv_event_t *e) {
    (void)e;
    load();
    open_page();
}

static void on_page(lv_event_t *e) {
    const bool next = lv_event_get_user_data(e) != NULL;
    const uint8_t pages = (uint8_t)((rlp_find_count(NULL) + ui_per_page() - 1U) / ui_per_page());
    if (next && s_pg + 1U < pages) {
        s_pg++;
    } else if (!next && s_pg > 0U) {
        s_pg--;
    } else {
        s_far = (uint8_t)(next ? s_far + 1U : s_far - 1U);
        s_pg = next ? 0U : UINT8_MAX; /* Then the last one */
        load();
    }
    open_page();
}

bool ui_find_back(void) {
    if (s_step == ASK) return false;
    if (s_step == PROJECTS || s_direct) {
        rlp_find_release();
        s_step = ASK;
    } else { /* The list is loaded again: both do not fit into the memory */
        s_step = PROJECTS;
        s_pg = s_old_pg;
        s_far = s_old_far;
        load();
    }
    open_page();
    return true;
}

void ui_find_left(void) {
    rlp_find_release();
    s_step = ASK;
}

static void fmt_size(char *out, size_t cap, uint32_t b) {
    if (b == 0U) out[0] = '\0';
    else if (b < 1024U) snprintf(out, cap, "%lu B", (unsigned long)b);
    else if (b < 1048576U) snprintf(out, cap, "%lu KB", (unsigned long)(b / 1024U));
    else snprintf(out, cap, "%lu.%lu MB", (unsigned long)(b >> 20), (unsigned long)((b & 0xFFFFFU) * 10U >> 20));
}

static void render_ask(void) {
    const ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Find files", RLP_VIEW_GET_APPS, true, &cw, &ch);
    const lv_coord_t bh = ui_btn_h(), bw = 72;
    g_ta_a = ui_input(body, 0, 2, cw - bw - UI_GAP, bh, "Words, or owner/project", s_words, false);
    ui_btn_accent(body, cw - bw, 2, bw, bh, "Search", on_go, NULL);
    lv_coord_t kh = ch - 124 - bh - 6; /* What the keyboard leaves */
    if (kh > bh) kh = bh;
    if (kh >= 24) {
        const lv_coord_t kw = ui_is_tall() ? cw : 150;
        ui_btn_surface(body, 0, bh + 6, kw, kh, rlp_find_kind_name(s_kind), on_kind, NULL);
        if (!ui_is_tall()) {
            lv_obj_t *l = ui_label(body, kw + UI_GAP, bh + 6, cw - kw - UI_GAP, UI_FONT_S, p.muted, "From GitHub, not checked");
            ui_one_line(l, UI_FONT_S);
        }
    }
    g_kb = ui_attach_kb(false, on_go, NULL);
    lv_keyboard_set_textarea(g_kb, g_ta_a);
}

void ui_render_find(void) {
    char msg[56];
    s_shown = rlp_find_state(msg, sizeof(msg));
    if (s_step == ASK) return render_ask();

    const ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame(s_step == FILES ? s_repo : s_words, RLP_VIEW_GET_APPS, true, &cw, &ch);
    const lv_coord_t bh = ui_btn_h(), nav_y = ch - bh - 6, list_h = nav_y - 22;
    const uint8_t per = ui_per_page();
    bool more;
    const uint16_t n = rlp_find_count(&more);
    const uint8_t pages = (uint8_t)((n + per - 1U) / per);
    if (s_shown == RLP_FIND_READY && s_pg >= pages) s_pg = pages > 0U ? (uint8_t)(pages - 1U) : 0U;

    lv_obj_t *note = ui_label(body, 0, 0, cw - 42, UI_FONT_S, p.muted,
                              s_step == FILES ? "Tap a file to save it on the card" : "From GitHub, not checked");
    ui_one_line(note, UI_FONT_S);
    if (s_shown == RLP_FIND_READY && n > 0U) {
        const uint16_t before = (uint16_t)(s_far * ((s_step == FILES ? RLP_FIND_FILES : RLP_FIND_REPOS) / per));
        char pg[16];
        snprintf(pg, sizeof(pg), "%u", (unsigned)(before + s_pg + 1U));
        lv_obj_t *l = ui_label(body, cw - 40, 0, 40, UI_FONT_S, p.muted, pg);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
    }

    if (s_shown == RLP_FIND_BUSY) {
        ui_empty_state(body, 16, cw, list_h, s_step == FILES ? "Reading the project..." : "Searching...", NULL, NULL, NULL);
    } else if (s_shown != RLP_FIND_READY) {
        ui_empty_state(body, 16, cw, list_h, msg[0] ? msg : "Wi-Fi is off.", "Try again", on_retry, NULL);
    } else if (n == 0U) {
        ui_empty_state(body, 16, cw, list_h, s_step == FILES ? "No files of this kind in it." : "No project found.", NULL, NULL, NULL);
    } else {
        const lv_coord_t rh = ui_is_big() ? 48 : 40;
        for (uint8_t i = 0; i < per && s_pg * per + i < n; ++i) {
            const uint16_t at = (uint16_t)(s_pg * per + i);
            ui_row_t r;
            memset(&r, 0, sizeof(r));
            if (s_step == PROJECTS) {
                rlp_find_repo_t x;
                if (!rlp_find_get_project(at, &x)) break;
                snprintf(r.title, sizeof(r.title), "%.39s", strchr(x.name, '/') + 1);
                snprintf(r.sub, sizeof(r.sub), "%.63s", x.about[0] ? x.about : x.name);
                snprintf(r.tag, sizeof(r.tag), "%lu *", (unsigned long)x.stars);
                r.has_letter = true;
                r.letter = r.title[0];
                r.letter_bg = ui_letter_color(r.title);
            } else {
                rlp_find_file_t x;
                if (!rlp_find_get_file(at, &x)) break;
                const char *name = strrchr(x.path, '/');
                const int dir = name ? (int)(name - x.path) : 0;
                snprintf(r.title, sizeof(r.title), "%.39s", name ? name + 1 : x.path);
                if (x.release) snprintf(r.sub, sizeof(r.sub), "Version %.*s", dir < 50 ? dir : 50, x.path);
                else snprintf(r.sub, sizeof(r.sub), "%.*s", dir < 63 ? dir : 63, dir > 0 ? x.path : "Main folder");
                if (!x.release && dir == 0) snprintf(r.sub, sizeof(r.sub), "Main folder");
                fmt_size(r.tag, sizeof(r.tag), x.size);
            }
            ui_row_btn(body, 0, 16 + (lv_coord_t)i * (rh + UI_GAP), cw, rh, &r, s_step == PROJECTS ? on_project : on_file,
                       (void *)(uintptr_t)at);
        }
    }

    const bool tall = ui_is_tall(), files = s_step == FILES;
    const lv_coord_t pw = tall ? 42 : 56, all = files ? (tall ? 42 : 66) : 0;
    const lv_coord_t kw = cw - 2 * pw - 2 * UI_GAP - (files ? all + UI_GAP : 0);
    lv_obj_t *b = ui_btn_surface(body, 0, nav_y, pw, bh, "Prev", on_page, NULL);
    if (s_shown != RLP_FIND_READY || (s_pg == 0U && s_far == 0U)) ui_disable_btn(b);
    ui_btn_surface(body, pw + UI_GAP, nav_y, kw, bh, rlp_find_kind_name(s_kind), on_kind, NULL);
    if (files) ui_btn_surface(body, pw + kw + 2 * UI_GAP, nav_y, all, bh, tall ? ".zip" : "All .zip", on_whole, NULL);
    b = ui_btn_surface(body, cw - pw, nav_y, pw, bh, "Next", on_page, (void *)1);
    if (s_shown != RLP_FIND_READY || (s_pg + 1U >= pages && (!more || s_far > 20U))) ui_disable_btn(b);
}

void ui_find_tick(void) {
    if (g_view != RLP_VIEW_FIND || s_step == ASK) return;
    const rlp_find_state_t st = rlp_find_state(NULL, 0);
    if (st == RLP_FIND_BUSY) ui_note_activity();
    if (st != s_shown) open_page();
}
