#include "ui_priv.h"
#include "network_manager/http_stream.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "boot/ui_boot.h"
#include "diagnostics_manager/crash_report.h"
#include "display/ili9341_driver.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hardware_manager/hardware_manager.h"
#include "logging_manager/logging_manager.h"
#include "network_manager/network_manager.h"
#include "pad.h"
#include "rlp_brand.h"
#include "app_manager/app_prefs.h"
#include "system_manager/clock.h"
#include "system_manager/destruct.h"
#include "system_manager/system_manager.h"
#include "touchscreen/xpt2046_driver.h"
#include "ui_text.h"
#include "storage_manager/storage_manager.h"
#include "vault/vault_board.h"
#include "update_manager/update_manager.h"
#include "web_ui/web_server.h"

/* Exactly four flat presets; text, muted and accent_fg keep >= 4.5:1 contrast. */
static const ui_palette_t k_presets[] = {
    { "Dark",          0x0B0F14U, 0x151C26U, 0x22D3EEU, 0xF1F5F9U, 0x94A3B8U, 0x2B3748U, 0x0B0F14U, 0U },
    { "Light",         0xF1F5F9U, 0xFFFFFFU, 0x0369A1U, 0x0F172AU, 0x475569U, 0xCBD5E1U, 0xFFFFFFU, 0U },
    { "Amber",         0x120D06U, 0x20180BU, 0xF59E0BU, 0xFEF3C7U, 0xD6B485U, 0x4A371CU, 0x120D06U, 0U },
    { "High contrast", 0x000000U, 0x0A0A0AU, 0xFFFF00U, 0xFFFFFFU, 0xD4D4D8U, 0xFFFFFFU, 0x000000U, 0U },
};

/* Shared single-threaded scratch buffers (keeps stack frames well below 1536 B). */
char g_ui_fmt[512];
char g_ui_san[512];
char g_ui_app_name[RLP_INST_NAME_MAX + 1U];
rlp_gh_release_t g_ui_rel;

/* Active screen widget pointers (cleared on every rebuild). */
lv_obj_t *g_hdr_wifi  = NULL;
lv_obj_t *g_dyn_lbl   = NULL;
lv_obj_t *g_dyn_sub   = NULL;
lv_obj_t *g_dyn_sub2  = NULL;
lv_obj_t *g_dyn_extra = NULL;
lv_obj_t *g_bl_lbl    = NULL;
lv_obj_t *g_prog_bar  = NULL;
lv_obj_t *g_prog_pct  = NULL;
lv_obj_t *g_prog_msg  = NULL;
lv_obj_t *g_prog_kb   = NULL;
lv_obj_t *g_kb        = NULL;
lv_obj_t *g_ta_a      = NULL;
lv_obj_t *g_ta_b      = NULL;
lv_obj_t *g_ta_c      = NULL;
lv_obj_t *g_ta_d      = NULL;

/* Cross-module state */
rlp_view_t g_view             = RLP_VIEW_HOME;
rlp_view_t g_back_view        = RLP_VIEW_HOME;
bool       g_refresh_view     = false;
bool       g_need_cal         = false;
bool       g_need_wipe        = false;
bool       g_need_format      = false;
bool       g_was_scanning     = false;
bool       g_was_gh_busy      = false;
bool       g_was_dl           = false;
bool       g_was_inst_busy    = false;
bool       g_was_fm_busy      = false;
bool       g_was_data_busy    = false;
bool       g_was_bkp_restoring = false;
bool       g_autostart_active = false;
uint8_t    g_autostart_left   = 0;
uint32_t   g_autostart_tick_ms = 0;
char       g_rec_reason[64];
char       g_note_title[40];
char       g_note_body[256];
char       g_last_inst_msg[80];
bool       g_last_inst_ok     = false;
char       g_last_inst_name[RLP_INST_NAME_MAX + 1U];

/* Local runtime state */
static lv_obj_t *s_toast_obj   = NULL;
static lv_obj_t *s_toast_lbl   = NULL;
static char      s_toast[96];
static uint32_t  s_toast_until = 0;
static uint32_t  s_toast_at    = 0;

static lv_obj_t *s_arm_btn     = NULL;
static uint32_t  s_arm_until   = 0;
static uint32_t  s_arm_orig_bg = 0;
static uint32_t  s_arm_orig_fg = 0;
static char      s_arm_orig_txt[32];

static lv_obj_t *s_mh_bar = NULL;
static lv_obj_t *s_mh_pct = NULL;
static lv_obj_t *s_mh_msg = NULL;

static bool      s_wipe_failed      = false;
static bool      s_boot_held        = false;
static bool      s_boot_hold_blocked = false;
static uint32_t  s_boot_hold_start  = 0;
static uint32_t  s_last_tick        = 0;
static uint32_t  s_last_act_ms      = 0;
static bool      s_dimmed           = false;
static bool      s_wake_eat_touch   = false;
static uint32_t  s_wake_release_ms  = 0;
static lv_obj_t *s_wake_guard       = NULL;
static bool      s_prev_touch_down  = false;

static bool      s_auto_checked     = false;
static uint8_t   s_dl_ticks         = 0;
static uint8_t   s_slow_ticks       = 0;

static bool      s_hs_active        = false;
static volatile bool s_sync_display = false;

void ui_autostart_cancel(void) {
    if (!g_autostart_active) return;
    g_autostart_active = false;
    g_refresh_view = true;
}

const ui_palette_t *ui_presets(size_t *out_count) {
    if (out_count) *out_count = sizeof(k_presets) / sizeof(k_presets[0]);
    return k_presets;
}

int ui_preset_idx(void) {
    const rlp_config_t *cfg = rlp_cfg_get();
    for (size_t i = 0; cfg && i < sizeof(k_presets) / sizeof(k_presets[0]); ++i) {
        if ((cfg->theme_bg & 0xFFFFFFU) == k_presets[i].bg && (cfg->theme_surface & 0xFFFFFFU) == k_presets[i].surface &&
            (cfg->theme_accent & 0xFFFFFFU) == k_presets[i].accent && (cfg->theme_text & 0xFFFFFFU) == k_presets[i].text) {
            return (int)i;
        }
    }
    return -1;
}

/* Own colours from the web page. The other colours follow from them, and all text stays readable. */
static ui_palette_t custom_pal(const rlp_config_t *cfg) {
    ui_palette_t p = { .name = "Custom" };
    p.bg = cfg->theme_bg & 0xFFFFFFU;
    p.surface = cfg->theme_surface & 0xFFFFFFU;
    p.text = rlp_ui_readable(cfg->theme_text & 0xFFFFFFU, p.bg, p.surface, 70U);
    p.accent = rlp_ui_readable(cfg->theme_accent & 0xFFFFFFU, p.bg, p.surface, 45U);
    p.muted = rlp_ui_readable(rlp_ui_mix_rgb(p.surface, p.text, 65U), p.bg, p.surface, 45U);
    p.border = rlp_ui_mix_rgb(p.surface, p.text, 20U);
    p.accent_fg = rlp_ui_readable(p.bg, p.accent, p.accent, 45U);
    return p;
}

ui_palette_t ui_pal(void) {
    const rlp_config_t *cfg = rlp_cfg_get();
    ui_palette_t p = k_presets[0];
    if (cfg) {
        const int i = ui_preset_idx();
        p = i >= 0 ? k_presets[i] : custom_pal(cfg);
    }
    p.line = rlp_ui_readable(rlp_ui_mix_rgb(p.surface, p.text, 45U), p.bg, p.surface, 32U);
    return p;
}

bool ui_is_big(void) {
    const rlp_config_t *cfg = rlp_cfg_get();
    return cfg && (cfg->ui_big_mode != 0);
}

lv_coord_t ui_btn_h(void)    { return ui_is_big() ? 44 : 40; }
lv_coord_t ui_hdr_h(void)    { return ui_is_big() ? 44 : 40; }
uint8_t    ui_per_page(void) { return (uint8_t)((ui_is_big() ? UI_PER_BIG : UI_PER_STD) + (ui_is_tall() ? 1U : 0U)); }

lv_coord_t ui_disp_w(void) {
    lv_coord_t w = lv_disp_get_hor_res(NULL);
    return w > 0 ? w : RLP_LCD_WIDTH;
}

lv_coord_t ui_disp_h(void) {
    lv_coord_t h = lv_disp_get_ver_res(NULL);
    return h > 0 ? h : RLP_LCD_HEIGHT;
}

bool ui_is_tall(void) { return ui_disp_h() > ui_disp_w(); }

uint32_t ui_mix_rgb(uint32_t a, uint32_t b, uint8_t pct_b) { return rlp_ui_mix_rgb(a, b, pct_b); }

char ui_ascii_upper(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - ('a' - 'A')) : c;
}

char ui_ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

int ui_str_cmp_ci(const char *a, const char *b) {
    while (*a && *b) {
        char ca = ui_ascii_lower(*a);
        char cb = ui_ascii_lower(*b);
        if (ca != cb) return (int)(unsigned char)ca - (int)(unsigned char)cb;
        a++;
        b++;
    }
    return (int)(unsigned char)ui_ascii_lower(*a) - (int)(unsigned char)ui_ascii_lower(*b);
}

void ui_format_friendly_name(const char *src, char *out, size_t out_sz) {
    if (!out || out_sz == 0U) return;
    snprintf(out, out_sz, "%s", src ? src : "");
    size_t len = strlen(out);
    if (len >= 4U && out[len - 4U] == '.' &&
        ui_ascii_lower(out[len - 3U]) == 'b' &&
        ui_ascii_lower(out[len - 2U]) == 'i' &&
        ui_ascii_lower(out[len - 1U]) == 'n') {
        out[len - 4U] = '\0';
        len -= 4U;
    }
    for (size_t i = 0U; i < len; ++i) {
        if (out[i] == '_' || out[i] == '-') out[i] = ' ';
    }
}

uint32_t ui_letter_color(const char *name) {
    static const uint32_t k_cols[] = {
        0x1D4ED8U, 0x0F766EU, 0x6D28D9U, 0xB45309U, 0xB91C1CU, 0x0369A1U
    };
    uint32_t h = 0U;
    if (name) {
        for (size_t i = 0U; name[i] != '\0'; ++i) {
            h = h * 31U + (unsigned char)name[i];
        }
    }
    return k_cols[h % (sizeof(k_cols) / sizeof(k_cols[0]))];
}

/* Setting a label always redraws it, so skip the call when the text is the same. */
static void set_text_if_new(lv_obj_t *lbl, const char *txt) {
    const char *cur = lv_label_get_text(lbl);
    if (!cur || strcmp(cur, txt) != 0) lv_label_set_text(lbl, txt);
}

void ui_set_san(lv_obj_t *lbl, const char *txt) {
    if (!lbl) return;
    rlp_ui_text_sanitize(g_ui_san, sizeof(g_ui_san), txt ? txt : "");
    set_text_if_new(lbl, g_ui_san);
}

void ui_set_san_fmt(lv_obj_t *lbl, const char *fmt, ...) {
    if (!lbl || !fmt) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_ui_fmt, sizeof(g_ui_fmt), fmt, ap);
    va_end(ap);
    rlp_ui_text_sanitize(g_ui_san, sizeof(g_ui_san), g_ui_fmt);
    set_text_if_new(lbl, g_ui_san);
}

void ui_note(lv_obj_t *lbl) {
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_height(lbl, (ui_is_tall() ? 2 : 1) * lv_font_get_line_height(&lv_font_montserrat_12));
}

void ui_one_line(lv_obj_t *lbl, const lv_font_t *font) {
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_height(lbl, lv_font_get_line_height(font));
}

static void sync_toast_ui(void) {
    if (!s_toast_obj || !s_toast_lbl) return;
    if (s_toast[0] != '\0' && (int32_t)(s_toast_until - lv_tick_get()) > 0) {
        ui_set_san(s_toast_lbl, s_toast);
        lv_obj_clear_flag(s_toast_obj, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_toast_obj);
    } else {
        lv_obj_add_flag(s_toast_obj, LV_OBJ_FLAG_HIDDEN);
    }
}

bool ui_at_board(void) {
    if (!rlp_live_from_web()) return true;
    ui_show_toast("Only at the board itself");
    return false;
}

void ui_show_toast(const char *msg) {
    rlp_ui_text_sanitize(s_toast, sizeof(s_toast), msg ? msg : "");
    s_toast_at = lv_tick_get();
    s_toast_until = s_toast_at + 3500U;
    sync_toast_ui();
}

void ui_disarm_confirm(void) {
    if (s_arm_btn && lv_obj_is_valid(s_arm_btn)) {
        const ui_palette_t p = ui_pal();
        lv_obj_set_style_bg_color(s_arm_btn, lv_color_hex(s_arm_orig_bg), 0);
        lv_obj_set_style_border_color(s_arm_btn, lv_color_hex(s_arm_orig_bg == p.surface ? p.line : s_arm_orig_bg), 0);
        lv_obj_t *lbl = lv_obj_get_child(s_arm_btn, 0);
        if (lbl) {
            lv_obj_set_style_text_color(lbl, lv_color_hex(s_arm_orig_fg), 0);
            ui_set_san(lbl, s_arm_orig_txt);
        }
        lbl = lv_obj_get_child(s_arm_btn, 1);
        if (lbl) lv_obj_set_style_text_color(lbl, lv_color_hex(p.muted), 0);
    }
    s_arm_btn = NULL;
    s_arm_until = 0;
}

bool ui_confirm_tap(lv_event_t *e, uint32_t orig_bg, uint32_t orig_fg,
                    const char *confirm_txt, const char *toast_msg) {
    lv_obj_t *btn = lv_event_get_target(e);
    uint32_t now = lv_tick_get();
    if (s_arm_btn == btn && (int32_t)(s_arm_until - now) > 0) {
        s_arm_btn = NULL;
        s_arm_until = 0;
        return true;
    }
    ui_disarm_confirm();
    s_arm_btn = btn;
    s_arm_until = now + 4000U;
    s_arm_orig_bg = orig_bg;
    s_arm_orig_fg = orig_fg;
    lv_obj_t *lbl = lv_obj_get_child(btn, 0);
    if (lbl) {
        snprintf(s_arm_orig_txt, sizeof(s_arm_orig_txt), "%s", lv_label_get_text(lbl));
        lv_obj_set_style_text_color(lbl, lv_color_hex(UI_DANGER_FG), 0);
        ui_set_san(lbl, confirm_txt ? confirm_txt : "Tap again");
    }
    lbl = lv_obj_get_child(btn, 1); /* The value in a settings row */
    if (lbl) lv_obj_set_style_text_color(lbl, lv_color_hex(UI_DANGER_FG), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(UI_DANGER_BG), 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(UI_DANGER_BG), 0);
    if (toast_msg) ui_show_toast(toast_msg);
    return false;
}

void ui_clear_refs(void) {
    s_arm_btn = NULL;
    s_arm_until = 0;
    s_toast_obj = NULL;
    s_toast_lbl = NULL;
    s_mh_bar = NULL;
    s_mh_pct = NULL;
    s_mh_msg = NULL;
    g_hdr_wifi = NULL;
    g_dyn_lbl = NULL;
    g_dyn_sub = NULL;
    g_dyn_sub2 = NULL;
    g_dyn_extra = NULL;
    g_bl_lbl = NULL;
    g_prog_bar = NULL;
    g_prog_pct = NULL;
    g_prog_msg = NULL;
    g_prog_kb = NULL;
    g_kb = NULL;
    g_ta_a = g_ta_b = g_ta_c = g_ta_d = NULL;
}

/* Downloads first; on Home the time opens the clock. */
static void on_hdr_tap(lv_event_t *e) {
    (void)e;
    uint8_t n = 0, bad = 0;
    rlp_dl_counts(&n, &bad, NULL);
    if (n > 0U || bad > 0U) ui_open_view(RLP_VIEW_DOWNLOADS);
    else if (g_view == RLP_VIEW_HOME) ui_open_view(RLP_VIEW_CLOCK);
}

void ui_update_hdr_wifi(void) {
    if (!g_hdr_wifi || !lv_obj_is_valid(g_hdr_wifi)) return;
    ui_palette_t p = ui_pal();
    rlp_net_status_t ns;
    rlp_net_get_status(&ns);
    char ssid[33], pass[RLP_AP_PASS_MAX + 1], ip[16];
    char now[12] = "", txt[32];
    struct tm t;
    if (g_view != RLP_VIEW_CLOCK && rlp_clock_now(&t)) {
        rlp_clock_fmt_time(now, sizeof(now), &t, rlp_pref_get(RLP_PREF_CLOCK_12H) != 0U);
    }
    const char *net = "Offline";
    uint32_t col = p.muted;
    if (rlp_net_hotspot_info(ssid, pass, ip)) {
        net = LV_SYMBOL_WIFI " AP";
        col = p.accent;
    } else if (ns.connected) {
        net = now[0] ? LV_SYMBOL_WIFI : LV_SYMBOL_WIFI " Wi-Fi";
        col = p.accent;
    } else if (ns.scanning) {
        net = now[0] ? "Scan" : "Scanning";
        col = p.text;
    }
    uint8_t dl_n = 0, dl_bad = 0, dl_pct = 0;
    rlp_dl_counts(&dl_n, &dl_bad, &dl_pct);
    if (dl_n > 0U) snprintf(now, sizeof(now), LV_SYMBOL_DOWNLOAD " %u%%", (unsigned)dl_pct);
    else if (dl_bad > 0U) snprintf(now, sizeof(now), LV_SYMBOL_WARNING);
    if ((dl_n > 0U || dl_bad > 0U) && ns.connected) net = LV_SYMBOL_WIFI;
    snprintf(txt, sizeof(txt), "%s%s%s", now, now[0] ? " " : "", net);
    lv_color_t c = lv_color_hex(col);
    if (lv_obj_get_style_text_color(g_hdr_wifi, LV_PART_MAIN).full != c.full) {
        lv_obj_set_style_text_color(g_hdr_wifi, c, 0);
    }
    set_text_if_new(g_hdr_wifi, txt);
}

bool ui_get_installed_app_display(char *out, size_t out_sz) {
    if (!out || out_sz == 0U) return false;
    out[0] = '\0';
    const rlp_ota_status_t *ota = rlp_update_get_status();
    if (ota->home_layout && ota->running_in_ota1) return false;
    char raw[RLP_INST_NAME_MAX + 1U];
    if (rlp_inst_app_name(raw, sizeof(raw)) && raw[0] != '\0') {
        ui_format_friendly_name(raw, out, out_sz);
        return out[0] != '\0';
    }
    if (ota->alt_img_valid && !rlp_update_is_launcher_name(ota->alt_name)) {
        ui_format_friendly_name(ota->alt_name, out, out_sz);
        return out[0] != '\0';
    }
    return false;
}

void ui_launch_installed_app(void) {
    if (rlp_inst_is_busy() || rlp_launcher_bkp_is_restoring()) {
        ui_show_toast("Wait for current job");
        return;
    }
    rlp_launcher_bkp_cancel();
    rlp_launcher_bkp_wait_idle(1000U);
    const rlp_ota_status_t *ota = rlp_update_get_status();
    if (ota->home_layout && ota->running_in_ota1) {
        ui_show_toast("Update not finished");
        return;
    }
    ui_show_toast("Press RESET to come back");
    lv_refr_now(NULL);
    esp_err_t err = rlp_update_start_other_slot();
    if (err == ESP_ERR_NOT_SUPPORTED) {
        ui_show_toast("Needs USB bootloader update");
    } else if (err == ESP_ERR_NOT_FINISHED) {
        ui_show_toast("Insert the SD card with this app");
    } else if (err != ESP_OK) {
        ui_show_toast(err == ESP_ERR_INVALID_STATE ? "Busy: job running" : "Could not start app");
    }
}

void ui_note_activity(void) {
    s_last_act_ms = lv_tick_get();
    if (s_dimmed) {
        s_dimmed = false;
        rlp_lcd_set_brightness(rlp_cfg_get()->brightness);
    }
}

void ui_on_nav(lv_event_t *e) {
    ui_open_view((rlp_view_t)(uintptr_t)lv_event_get_user_data(e));
}

void ui_on_kb_done(lv_event_t *e) {
    (void)e;
    if (g_kb) lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
}

void ui_on_ta_focus(lv_event_t *e) {
    if (g_kb) {
        lv_obj_clear_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(g_kb);
        lv_keyboard_set_textarea(g_kb, lv_event_get_target(e));
    }
}

/* =========================================================================
 * SHARED FLAT UI WIDGET HELPERS
 * ========================================================================= */
/* Square corners match the text accents and draw faster: no edge masks. */
static void flat_base(lv_obj_t *obj, uint32_t bg, uint32_t border, uint8_t bw) {
    lv_obj_set_style_bg_color(obj, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, bw, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(border), 0);
    lv_obj_set_style_radius(obj, 0, 0);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

/* ASCII accent: a '+' in each corner. Drawn on the panel itself, so it needs no extra objects. */
static void on_panel_draw(lv_event_t *e) {
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target(e), &a);
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = &lv_font_unscii_8;
    ui_palette_t p = ui_pal();
    d.color = lv_color_hex(ui_mix_rgb(p.border, p.accent, 65));
    for (int i = 0; i < 4; ++i) {
        lv_point_t pt = { (i & 1) ? a.x2 - 8 : a.x1 + 1, (i & 2) ? a.y2 - 8 : a.y1 + 1 };
        lv_draw_letter(ctx, &d, &pt, '+');
    }
}

void ui_bar_set(lv_obj_t *bar, unsigned pct) {
    char txt[48];
    size_t len = (size_t)(lv_obj_get_style_width(bar, LV_PART_MAIN) / 8) + 1U;
    if (len > sizeof(txt)) len = sizeof(txt);
    rlp_ui_ascii_bar(txt, len, pct);
    set_text_if_new(bar, txt);
}

lv_obj_t *ui_bar(lv_obj_t *par, lv_coord_t x, lv_coord_t y, lv_coord_t w, unsigned pct) {
    lv_obj_t *b = ui_label(par, x, y, w, &lv_font_unscii_8, ui_pal().accent, "");
    lv_label_set_long_mode(b, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(b, LV_TEXT_ALIGN_CENTER, 0);
    ui_bar_set(b, pct);
    return b;
}

lv_obj_t *ui_panel(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                   lv_coord_t w, lv_coord_t h, const ui_palette_t *p) {
    lv_obj_t *o = lv_obj_create(par);
    lv_obj_set_size(o, w, h);
    lv_obj_set_pos(o, x, y);
    flat_base(o, p->surface, p->border, ui_is_big() ? 2 : 1);
    lv_obj_set_style_pad_all(o, 8, 0);
    lv_obj_add_event_cb(o, on_panel_draw, LV_EVENT_DRAW_POST, NULL);
    return o;
}

lv_obj_t *ui_btn(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                 lv_coord_t w, lv_coord_t h, uint32_t bg, uint32_t fg,
                 const char *txt, lv_event_cb_t cb, void *ud) {
    ui_palette_t p = ui_pal();
    lv_obj_t *b = lv_btn_create(par);
    lv_obj_set_size(b, w, h);
    lv_obj_set_pos(b, x, y);
    uint32_t bdr = (bg == p.accent || bg == UI_DANGER_BG) ? bg : p.line;
    flat_base(b, bg, bdr, ui_is_big() ? 2 : 1);
    lv_obj_set_style_bg_color(b, lv_color_hex(ui_mix_rgb(bg, p.text, 18)), LV_STATE_PRESSED);
    lv_obj_set_style_pad_all(b, 4, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);

    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(fg), 0);
    ui_one_line(l, &lv_font_montserrat_14);
    ui_set_san(l, txt ? txt : "");
    lv_obj_center(l);
    return b;
}

lv_obj_t *ui_btn_accent(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                        lv_coord_t w, lv_coord_t h, const char *txt,
                        lv_event_cb_t cb, void *ud) {
    ui_palette_t p = ui_pal();
    return ui_btn(par, x, y, w, h, p.accent, p.accent_fg, txt, cb, ud);
}

lv_obj_t *ui_btn_surface(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                         lv_coord_t w, lv_coord_t h, const char *txt,
                         lv_event_cb_t cb, void *ud) {
    ui_palette_t p = ui_pal();
    return ui_btn(par, x, y, w, h, p.surface, p.text, txt, cb, ud);
}

lv_obj_t *ui_btn_danger(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                        lv_coord_t w, lv_coord_t h, const char *txt,
                        lv_event_cb_t cb, void *ud) {
    return ui_btn(par, x, y, w, h, UI_DANGER_BG, UI_DANGER_FG, txt, cb, ud);
}

void ui_disable_btn(lv_obj_t *b) {
    if (!b) return;
    lv_obj_add_state(b, LV_STATE_DISABLED);
    /* One look for all of them, whatever the button was: no fill, weak edge, text still readable */
    const ui_palette_t p = ui_pal();
    lv_obj_set_style_color_filter_opa(b, LV_OPA_TRANSP, LV_STATE_DISABLED);
    lv_obj_set_style_bg_color(b, lv_color_hex(p.bg), LV_STATE_DISABLED);
    lv_obj_set_style_border_color(b, lv_color_hex(p.border), LV_STATE_DISABLED);
    lv_obj_t *l = lv_obj_get_child(b, 0);
    if (l) lv_obj_set_style_text_color(l, lv_color_hex(ui_mix_rgb(p.bg, p.muted, 75)), 0);
}

lv_obj_t *ui_label(lv_obj_t *par, lv_coord_t x, lv_coord_t y, lv_coord_t w,
                   const lv_font_t *font, uint32_t col, const char *txt) {
    lv_obj_t *l = lv_label_create(par);
    if (w > 0) lv_obj_set_width(l, w);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    ui_set_san(l, txt ? txt : "");
    return l;
}

lv_obj_t *ui_letter_sq(lv_obj_t *par, lv_coord_t sz, char ch, uint32_t bg) {
    lv_obj_t *sq = lv_obj_create(par);
    lv_obj_set_size(sq, sz, sz);
    flat_base(sq, bg, bg, 0);
    lv_obj_set_style_pad_all(sq, 0, 0);
    lv_obj_clear_flag(sq, LV_OBJ_FLAG_CLICKABLE);
    char buf[2] = { ch ? ui_ascii_upper(ch) : 'A', '\0' };
    lv_obj_t *l = lv_label_create(sq);
    lv_label_set_text(l, buf);
    lv_obj_set_style_text_font(l, sz >= 40 ? &lv_font_montserrat_20 : &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(UI_WHITE), 0);
    lv_obj_center(l);
    return sq;
}

lv_obj_t *ui_row_btn(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                     lv_coord_t w, lv_coord_t h, const ui_row_t *r,
                     lv_event_cb_t cb, void *ud) {
    ui_palette_t p = ui_pal();
    lv_obj_t *b = lv_btn_create(par);
    lv_obj_set_size(b, w, h);
    lv_obj_set_pos(b, x, y);
    flat_base(b, p.surface, p.line, ui_is_big() ? 2 : 1);
    lv_obj_set_style_bg_color(b, lv_color_hex(ui_mix_rgb(p.surface, p.accent, 22)), LV_STATE_PRESSED);
    lv_obj_set_style_pad_all(b, 0, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);

    lv_coord_t tx = 8;
    if (r->has_letter) {
        lv_coord_t sq_sz = (h >= 44) ? 32 : 28;
        lv_obj_t *sq = ui_letter_sq(b, sq_sz, r->letter, r->letter_bg);
        lv_obj_align(sq, LV_ALIGN_LEFT_MID, 6, 0);
        tx = sq_sz + 14;
    }

    lv_coord_t tag_w = r->tag[0] ? (ui_is_tall() ? 62 : 74) : 0;
    if (r->tag[0]) {
        uint32_t tbg = r->danger_tag ? UI_DANGER_BG : (r->accent_tag ? p.accent : p.bg);
        uint32_t tfg = r->danger_tag ? UI_DANGER_FG : (r->accent_tag ? p.accent_fg : p.muted);
        lv_obj_t *tag = lv_obj_create(b);
        lv_obj_set_size(tag, tag_w, 22);
        flat_base(tag, tbg, r->accent_tag || r->danger_tag ? tbg : p.border, 1);
        lv_obj_set_style_pad_all(tag, 0, 0);
        lv_obj_clear_flag(tag, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(tag, LV_ALIGN_RIGHT_MID, -6, 0);
        lv_obj_t *tl = lv_label_create(tag);
        lv_obj_set_style_text_font(tl, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(tl, lv_color_hex(tfg), 0);
        ui_one_line(tl, &lv_font_montserrat_12);
        ui_set_san(tl, r->tag);
        lv_obj_center(tl);
    }

    lv_coord_t tw = w - tx - (tag_w ? (tag_w + 14) : 10);
    const lv_coord_t ih = h - 2 * lv_obj_get_style_border_width(b, 0); /* Two lines of 16 and 15, 2 apart */
    const lv_coord_t ty = (ih - (r->sub[0] ? 33 : 16)) / 2;
    lv_obj_t *l1 = ui_label(b, tx, ty, tw,
                            &lv_font_montserrat_14, p.text, r->title);
    ui_one_line(l1, &lv_font_montserrat_14);
    if (r->sub[0]) {
        lv_obj_t *l2 = ui_label(b, tx, ty + 18, tw,
                                &lv_font_montserrat_12, p.muted, r->sub);
        ui_one_line(l2, &lv_font_montserrat_12);
    }
    return b;
}

lv_obj_t *ui_value_row(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                       lv_coord_t w, lv_coord_t h, const char *name,
                       const char *val, lv_event_cb_t cb, void *ud) {
    ui_palette_t p = ui_pal();
    lv_obj_t *b = lv_btn_create(par);
    lv_obj_set_size(b, w, h);
    lv_obj_set_pos(b, x, y);
    flat_base(b, p.surface, p.line, ui_is_big() ? 2 : 1);
    lv_obj_set_style_bg_color(b, lv_color_hex(ui_mix_rgb(p.surface, p.accent, 22)), LV_STATE_PRESSED);
    lv_obj_set_style_pad_all(b, 0, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);

    /* The name must stay the first child: ui_confirm_tap() writes into it. */
    lv_obj_t *l1 = ui_label(b, 10, 0, 0, &lv_font_montserrat_14, p.text, name);
    lv_obj_t *l2 = ui_label(b, 0, 0, 0, &lv_font_montserrat_12, p.muted, val ? val : "");
    const char *vt = lv_label_get_text(l2);
    lv_coord_t vw = lv_txt_get_width(vt, strlen(vt), &lv_font_montserrat_12, 0, LV_TEXT_FLAG_NONE) + 2;
    if (vw > w / 2 - 20) vw = w / 2 - 20;
    lv_obj_set_width(l2, vw);

    lv_obj_set_width(l1, w - vw - 26);
    ui_one_line(l1, &lv_font_montserrat_14);
    lv_obj_align(l1, LV_ALIGN_LEFT_MID, 10, 0);

    ui_one_line(l2, &lv_font_montserrat_12);
    lv_obj_set_style_text_align(l2, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(l2, LV_ALIGN_RIGHT_MID, -10, 0);
    return b;
}

void ui_pager(lv_obj_t *par, lv_coord_t y, lv_coord_t w,
              uint16_t page, uint16_t n_pages,
              lv_event_cb_t on_prev, lv_event_cb_t on_next,
              const char *extra_txt, lv_event_cb_t on_extra,
              bool extra_accent) {
    ui_palette_t p = ui_pal();
    lv_coord_t bh = ui_btn_h();
    if (n_pages == 0U) n_pages = 1U;
    const bool tall = ui_is_tall();
    lv_coord_t pw = tall ? 52 : 62, nw = pw, gw = tall ? 30 : 40;
    lv_coord_t ew = extra_txt ? (w - pw - nw - gw - 3 * UI_GAP) : 0;
    if (!extra_txt) {
        pw = 92;
        nw = 92;
        gw = w - pw - nw - 2 * UI_GAP;
    }

    lv_obj_t *pb = ui_btn_surface(par, 0, y, pw, bh, "Prev", on_prev, NULL);
    if (page == 0U) ui_disable_btn(pb);

    char pbuf[16];
    snprintf(pbuf, sizeof(pbuf), "%u/%u", (unsigned)(page + 1U), (unsigned)n_pages);
    lv_obj_t *pg = ui_label(par, pw + UI_GAP, y + (bh - 14) / 2, gw,
                            &lv_font_montserrat_12, p.muted, pbuf);
    lv_obj_set_style_text_align(pg, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *nb = ui_btn_surface(par, pw + gw + 2 * UI_GAP, y, nw, bh, "Next", on_next, NULL);
    if (page + 1U >= n_pages) ui_disable_btn(nb);

    if (extra_txt && ew > 0) {
        lv_coord_t ex = w - ew;
        if (extra_accent) ui_btn_accent(par, ex, y, ew, bh, extra_txt, on_extra, NULL);
        else ui_btn_surface(par, ex, y, ew, bh, extra_txt, on_extra, NULL);
    }
}

void ui_empty_state(lv_obj_t *par, lv_coord_t y, lv_coord_t w, lv_coord_t h,
                    const char *msg, const char *btn_txt,
                    lv_event_cb_t cb, void *ud) {
    ui_palette_t p = ui_pal();
    lv_obj_t *c = ui_panel(par, 0, y, w, h, &p);
    lv_obj_t *l = ui_label(c, 8, btn_txt ? 12 : (h / 2 - 20), w - 32,
                           &lv_font_montserrat_14, p.text, msg);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    if (btn_txt && cb) {
        lv_coord_t bh = ui_btn_h();
        lv_coord_t bw = w - 48;
        if (bw > 180) bw = 180;
        ui_btn_accent(c, (w - 16 - bw) / 2, h - bh - 20, bw, bh, btn_txt, cb, ud);
    }
}

void ui_progress_card(lv_obj_t *par, lv_coord_t w, lv_coord_t h,
                      const char *name, const char *msg, uint8_t pct,
                      uint32_t done_kb, uint32_t total_kb,
                      const char *hint, const char *btn_txt,
                      lv_event_cb_t on_btn, bool btn_danger) {
    ui_palette_t p = ui_pal();
    lv_obj_t *c = ui_panel(par, 0, 0, w, h, &p);
    lv_coord_t iw = w - 16;

    lv_obj_t *sq = ui_letter_sq(c, 40, name && name[0] ? name[0] : 'A', ui_letter_color(name));
    lv_obj_set_pos(sq, 0, 0);

    lv_obj_t *nm = ui_label(c, 48, 0, iw - 48, &lv_font_montserrat_14, p.text,
                            name ? name : "Working");
    ui_one_line(nm, &lv_font_montserrat_14);

    g_prog_msg = ui_label(c, 48, 22, iw - 48, &lv_font_montserrat_12, p.muted,
                          msg ? msg : "Working...");
    ui_one_line(g_prog_msg, &lv_font_montserrat_12);
    lv_obj_set_height(g_prog_msg, 2 * lv_font_get_line_height(&lv_font_montserrat_12)); /* Errors need two lines */

    g_prog_bar = ui_bar(c, 0, 56, iw, pct);

    char pbuf[16];
    snprintf(pbuf, sizeof(pbuf), "%u%%", (unsigned)(pct > 100U ? 100U : pct));
    g_prog_pct = ui_label(c, 0, 74, 60, &lv_font_montserrat_14, p.accent, pbuf);

    char kbuf[32];
    if (total_kb > 0U) {
        snprintf(kbuf, sizeof(kbuf), "%lu / %lu KB", (unsigned long)done_kb, (unsigned long)total_kb);
    } else if (done_kb > 0U) {
        snprintf(kbuf, sizeof(kbuf), "%lu KB", (unsigned long)done_kb);
    } else {
        kbuf[0] = '\0';
    }
    g_prog_kb = ui_label(c, 64, 76, iw - 64, &lv_font_montserrat_12, p.muted, kbuf);
    lv_obj_set_style_text_align(g_prog_kb, LV_TEXT_ALIGN_RIGHT, 0);

    if (btn_txt && on_btn) {
        lv_coord_t bh = ui_btn_h();
        lv_coord_t bw = 136;
        lv_coord_t by = h - 16 - bh - (hint ? (ui_is_tall() ? 34 : 18) : 0);
        if (btn_danger) ui_btn_danger(c, (iw - bw) / 2, by, bw, bh, btn_txt, on_btn, NULL);
        else ui_btn_accent(c, (iw - bw) / 2, by, bw, bh, btn_txt, on_btn, NULL);
    }

    if (hint) {
        lv_obj_t *hl = ui_label(c, 0, h - (ui_is_tall() ? 46 : 30), iw, &lv_font_montserrat_12, p.muted, hint);
        lv_obj_set_style_text_align(hl, LV_TEXT_ALIGN_CENTER, 0);
        ui_note(hl);
    }
}

/* Long text shows its start until someone types. */
void ui_field_set(lv_obj_t *ta, const char *txt) {
    lv_textarea_set_text(ta, txt);
    lv_obj_scroll_to_x(ta, 0, LV_ANIM_OFF); /* Also stops the scrolling that set_text began */
}

lv_obj_t *ui_input(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                   lv_coord_t w, lv_coord_t h, const char *placeholder,
                   const char *initial, bool password) {
    ui_palette_t p = ui_pal();
    lv_obj_t *ta = lv_textarea_create(par);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_password_mode(ta, password);
    if (placeholder) lv_textarea_set_placeholder_text(ta, placeholder);
    lv_obj_set_size(ta, w, h);
    lv_obj_set_pos(ta, x, y);
    flat_base(ta, p.surface, p.line, ui_is_big() ? 2 : 1);
    lv_obj_set_style_border_color(ta, lv_color_hex(p.accent), LV_STATE_FOCUSED);
    lv_obj_set_style_text_color(ta, lv_color_hex(p.text), 0);
    lv_obj_set_style_text_font(ta, &lv_font_montserrat_14, 0);
    lv_obj_set_style_pad_hor(ta, 8, 0);
    lv_obj_set_style_pad_ver(ta, (h - lv_font_get_line_height(&lv_font_montserrat_14)) / 2 - (ui_is_big() ? 2 : 1), 0);
    if (initial) ui_field_set(ta, initial);
    lv_obj_add_event_cb(ta, ui_on_ta_focus, LV_EVENT_FOCUSED, NULL);
    return ta;
}

lv_obj_t *ui_attach_kb(bool numeric, lv_event_cb_t on_ready, lv_event_cb_t on_cancel) {
    ui_palette_t p = ui_pal();
    lv_obj_t *kb = lv_keyboard_create(lv_scr_act());
    if (numeric) lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_NUMBER);
    lv_obj_set_size(kb, ui_disp_w(), 124);
    flat_base(kb, p.bg, p.border, 1);
    lv_obj_set_style_radius(kb, 0, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(kb, lv_color_hex(p.surface), LV_PART_ITEMS);
    lv_obj_set_style_text_color(kb, lv_color_hex(p.text), LV_PART_ITEMS);
    /* Keys such as Enter and Shift */
    lv_obj_set_style_bg_color(kb, lv_color_hex(ui_mix_rgb(p.surface, p.text, 18)), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(kb, lv_color_hex(p.text), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(kb, lv_color_hex(p.accent), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(kb, lv_color_hex(p.accent_fg), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_event_cb(kb, on_ready ? on_ready : ui_on_kb_done, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, on_cancel ? on_cancel : ui_on_kb_done, LV_EVENT_CANCEL, NULL);
    return kb;
}

/* Without LV_DRAW_COMPLEX, LVGL fills the whole slider, whatever its value. So the filled part is drawn here. */
static void on_slider_part(lv_event_t *e) {
    lv_obj_draw_part_dsc_t *d = lv_event_get_draw_part_dsc(e);
    if (d->part != LV_PART_INDICATOR || !d->rect_dsc || !d->draw_area) return;
    lv_draw_rect_dsc_t fill;
    lv_draw_rect_dsc_init(&fill);
    fill.bg_color = d->rect_dsc->bg_color;
    lv_draw_rect(d->draw_ctx, &fill, d->draw_area);
    d->rect_dsc->bg_opa = LV_OPA_TRANSP;
}

void ui_style_slider(lv_obj_t *sl, const ui_palette_t *p) {
    lv_obj_set_style_bg_color(sl, lv_color_hex(p->surface), LV_PART_MAIN);
    lv_obj_set_style_border_width(sl, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(sl, lv_color_hex(p->line), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, lv_color_hex(p->accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, lv_color_hex(p->text), LV_PART_KNOB);
    lv_obj_set_style_border_width(sl, 2, LV_PART_KNOB);
    lv_obj_set_style_border_color(sl, lv_color_hex(p->accent), LV_PART_KNOB);
    lv_obj_set_style_pad_all(sl, ui_is_big() ? 8 : 6, LV_PART_KNOB);
    lv_obj_set_style_radius(sl, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(sl, 0, LV_PART_INDICATOR);
    lv_obj_set_style_radius(sl, 0, LV_PART_KNOB);
    lv_obj_add_event_cb(sl, on_slider_part, LV_EVENT_DRAW_PART_BEGIN, NULL);
}

static void on_back(lv_event_t *e) {
    (void)e;
    if (g_view == RLP_VIEW_DESTRUCT && ui_destruct_handle_back()) return;
    if (g_view == RLP_VIEW_VAULT && ui_vault_handle_back()) return;
    ui_open_view(g_back_view);
}

lv_obj_t *ui_frame(const char *title, rlp_view_t back_to, bool show_back,
                   lv_coord_t *out_cw, lv_coord_t *out_ch) {
    ui_clear_refs();
    g_back_view = back_to;

    ui_palette_t p = ui_pal();
    lv_coord_t sw = ui_disp_w();
    lv_coord_t sh = ui_disp_h();
    lv_coord_t hh = ui_hdr_h();
    const bool tall = ui_is_tall();

    lv_obj_t *scr = lv_scr_act();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(p.bg), 0);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *hdr = lv_obj_create(scr);
    lv_obj_set_size(hdr, sw, hh);
    lv_obj_set_pos(hdr, 0, 0);
    flat_base(hdr, p.surface, p.border, 1);
    lv_obj_set_style_border_side(hdr, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_pad_all(hdr, 0, 0);

    lv_coord_t tx = UI_PAD, back_w = 0;
    if (show_back) {
        lv_coord_t bw = tall ? 40 : ui_is_big() ? 72 : 68;
        lv_obj_t *bk = ui_btn(hdr, 0, 0, bw, hh, p.surface, p.text,
                              tall ? LV_SYMBOL_LEFT : LV_SYMBOL_LEFT " Back", on_back, NULL);
        lv_obj_set_style_border_width(bk, 0, 0);
        lv_obj_set_style_radius(bk, 0, 0);
        back_w = bw;
        tx = bw + 4;
    }

    /* ASCII accent in front of the title: the eye on Home, a marker elsewhere. */
    if (!show_back || !tall) {
        const char *mark = show_back ? "//" : "(o)";
        lv_coord_t mark_w = (lv_coord_t)(strlen(mark) * 8U);
        lv_obj_t *mk = ui_label(hdr, 0, 0, mark_w, &lv_font_unscii_8, p.accent, mark);
        lv_obj_align(mk, LV_ALIGN_LEFT_MID, tx, 0);
        tx += mark_w + (show_back ? 5 : 8);
    }

    lv_coord_t wifi_w = tall ? 74 : 82;
    lv_coord_t tw = sw - tx - wifi_w - UI_PAD - 4;
    const lv_font_t *tf = show_back ? &lv_font_montserrat_14 : &lv_font_montserrat_20;
    lv_obj_t *tl = ui_label(hdr, tx, 0, tw, tf, p.text, title ? title : RLP_BRAND_NAME);
    ui_one_line(tl, tf);
    lv_obj_align(tl, LV_ALIGN_LEFT_MID, tx, 0);

    g_hdr_wifi = ui_label(hdr, 0, 0, wifi_w, &lv_font_montserrat_12, p.muted, "");
    lv_obj_set_style_text_align(g_hdr_wifi, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(g_hdr_wifi, LV_ALIGN_RIGHT_MID, -UI_PAD, 0);
    lv_obj_add_flag(g_hdr_wifi, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(g_hdr_wifi, 12);
    lv_obj_add_event_cb(g_hdr_wifi, on_hdr_tap, LV_EVENT_CLICKED, NULL);
    ui_update_hdr_wifi();

    lv_obj_t *body = lv_obj_create(scr);
    lv_obj_set_size(body, sw - 2 * UI_PAD, sh - hh);
    lv_obj_set_pos(body, UI_PAD, hh);
    lv_obj_set_style_bg_color(body, lv_color_hex(p.bg), 0);
    lv_obj_set_style_border_width(body, 0, 0);
    lv_obj_set_style_radius(body, 0, 0);
    lv_obj_set_style_pad_all(body, 0, 0);
    lv_obj_clear_flag(body, LV_OBJ_FLAG_SCROLLABLE);

    s_toast_obj = lv_obj_create(scr);
    /* Messages use the place of the title, so they never cover a button, such as one that says "Tap again" */
    lv_obj_set_size(s_toast_obj, sw - back_w, hh);
    lv_obj_set_pos(s_toast_obj, back_w, 0);
    flat_base(s_toast_obj, p.surface, p.accent, 2);
    lv_obj_set_style_border_side(s_toast_obj, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_pad_hor(s_toast_obj, UI_PAD, 0);
    lv_obj_set_style_pad_ver(s_toast_obj, 0, 0);
    lv_obj_clear_flag(s_toast_obj, LV_OBJ_FLAG_CLICKABLE);

    s_toast_lbl = lv_label_create(s_toast_obj);
    lv_obj_set_width(s_toast_lbl, sw - back_w - 2 * UI_PAD);
    lv_obj_set_style_max_height(s_toast_lbl, 2 * lv_font_get_line_height(&lv_font_montserrat_12), 0);
    lv_label_set_long_mode(s_toast_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(s_toast_lbl, &lv_font_montserrat_12, 0);
    lv_obj_align(s_toast_lbl, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_text_color(s_toast_lbl, lv_color_hex(p.accent), 0);
    sync_toast_ui();

    if (out_cw) *out_cw = sw - 2 * UI_PAD;
    if (out_ch) *out_ch = sh - hh;
    return body;
}

/* =========================================================================
 * SYSTEM SCREENS (Recovery / Safe Mode, Move Home, Wipe)
 * ========================================================================= */
static void on_sys_reboot(lv_event_t *e) {
    (void)e;
    rlp_sys_safe_restart("ui");
}

static void on_rec_restore_cfg(lv_event_t *e) {
    (void)e;
    esp_err_t err = rlp_cfg_restore_from_storage();
    if (err == ESP_OK) {
        ui_apply_display_cfg();
        lv_obj_invalidate(lv_scr_act());
    }
    ui_show_toast(err == ESP_OK ? "Settings restored" : "No backup found");
    g_refresh_view = true;
}

static void on_rec_bkp_restore(lv_event_t *e) {
    if (!ui_at_board()) return;
    if (!ui_confirm_tap(e, ui_pal().surface, ui_pal().text, "Tap again", "Restores saved launcher")) return;
    if (rlp_launcher_bkp_start_restore_latest() == ESP_OK) {
        ui_open_view(RLP_VIEW_INSTALL);
    } else {
        ui_show_toast("No valid backup on card");
    }
}

static void on_rec_erase(lv_event_t *e) {
    if (!ui_at_board()) return;
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again: erase all", "Settings, passwords, vault are lost")) return;
    if (rlp_storage_erase_settings() == ESP_OK) rlp_sys_safe_restart("settings erased");
    ui_show_toast("Could not erase");
}

static void on_rec_rollback(lv_event_t *e) {
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again", "Restores previous version")) return;
    const rlp_ota_status_t *ota = rlp_update_get_status();
    if (!ota->pending_verify && ota->home_layout &&
        (!ota->alt_img_valid || rlp_update_is_launcher_name(ota->alt_name))) {
        if (rlp_launcher_bkp_start_restore_latest() == ESP_OK) {
            ui_open_view(RLP_VIEW_INSTALL);
            return;
        }
    }
    const esp_err_t rerr = rlp_update_rollback_and_reboot();
    if (rerr == ESP_ERR_INVALID_VERSION) {
        ui_vault_old_launcher(true);
    } else if (rerr != ESP_OK) {
        ui_show_toast("No backup available");
    }
}

void ui_render_recovery(void) {
    ui_palette_t p = ui_pal();
    bool in_safe = (rlp_sys_get_state() == RLP_SYS_SAFE_MODE);
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame(in_safe ? "Safe mode" : "Recovery",
                              RLP_VIEW_ADVANCED, true, &cw, &ch);
    const rlp_boot_state_t *bs = rlp_sys_boot_state_get();

    ui_set_san_fmt(ui_label(body, 0, 4, cw, &lv_font_montserrat_12, p.text, ""),
                   "Reason: %s", g_rec_reason[0] ? g_rec_reason : "Manual recovery");
    ui_set_san_fmt(ui_label(body, 0, 20, cw, &lv_font_montserrat_12, p.muted, ""),
                   "Boot #%lu  Fails: %lu  Prev: %s",
                   (unsigned long)bs->boot_count,
                   (unsigned long)bs->consecutive_fails,
                   bs->prev_good_version[0] ? bs->prev_good_version : "-");

    lv_coord_t bh = ui_btn_h();
    const bool damaged = rlp_storage_get_info()->nvs_damaged; /* The list of copies is in there, too */
    bool has_bkp = damaged || rlp_launcher_bkp_has_any();
    lv_coord_t log_y = 38;
    lv_coord_t bkp_h = has_bkp ? (bh + UI_GAP) : 0;
    lv_coord_t log_h = ch - log_y - bh - UI_GAP - bkp_h - 4;
    if (log_h < 40) log_h = 40;

    lv_obj_t *box = ui_panel(body, 0, log_y, cw, log_h, &p);
    lv_obj_set_style_pad_all(box, 4, 0);
    size_t n = rlp_log_count();
    size_t lines = (size_t)(log_h / 14);
    if (lines > 4U) lines = 4U;
    size_t start = (n > lines) ? (n - lines) : 0U;
    lv_coord_t ly = 0;
    for (size_t i = start; i < n; ++i) {
        rlp_log_entry_t e;
        if (rlp_log_get(i, &e)) {
            lv_obj_t *l = ui_label(box, 0, ly, cw - 12, &lv_font_montserrat_12,
                                   e.level == RLP_LOG_ERR ? p.text : p.muted, "");
            ui_one_line(l, &lv_font_montserrat_12);
            ui_set_san_fmt(l, "[%s] %s", e.tag, e.msg);
            ly += 14;
        }
    }

    lv_coord_t by = ch - bh - 4;
    if (damaged) {
        ui_btn_danger(body, 0, by - bh - UI_GAP, cw, bh, "Erase settings", on_rec_erase, NULL);
    } else if (has_bkp) {
        ui_btn_surface(body, 0, by - bh - UI_GAP, cw, bh, "Restore launcher backup",
                       on_rec_bkp_restore, NULL);
    }
    lv_coord_t bw = (cw - 2 * UI_GAP) / 3;
    ui_btn_surface(body, 0, by, bw, bh, "Restore", on_rec_restore_cfg, NULL);
    ui_btn_danger(body, bw + UI_GAP, by, bw, bh, "Rollback", on_rec_rollback, NULL);
    ui_btn_accent(body, 2 * (bw + UI_GAP), by, bw, bh, "Restart", on_sys_reboot, NULL);
}

void rlp_app_ui_show_move_home(uint8_t pct, const char *msg) {
    if (!s_mh_bar || !lv_obj_is_valid(s_mh_bar)) {
        ui_clear_refs();
        ui_palette_t p = ui_pal();
        lv_obj_t *scr = lv_scr_act();
        lv_obj_clean(scr);
        rlp_ui_boot_forget();
        lv_obj_set_style_bg_color(scr, lv_color_hex(p.bg), 0);
        lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *t = ui_label(scr, 0, 0, ui_disp_w() - 16, &lv_font_montserrat_20, p.text,
                               "Finishing update");
        lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(t, LV_ALIGN_CENTER, 0, -44);

        s_mh_msg = ui_label(scr, 0, 0, ui_disp_w() - 24, &lv_font_montserrat_12, p.muted, "");
        lv_obj_set_style_text_align(s_mh_msg, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(s_mh_msg, LV_ALIGN_CENTER, 0, -14);

        s_mh_bar = ui_bar(scr, 0, 0, ui_disp_w() - 64, 0);
        lv_obj_align(s_mh_bar, LV_ALIGN_CENTER, 0, 12);

        s_mh_pct = ui_label(scr, 0, 0, 64, &lv_font_montserrat_14, p.accent, "0%");
        lv_obj_set_style_text_align(s_mh_pct, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(s_mh_pct, LV_ALIGN_CENTER, 0, 38);

        lv_obj_t *w = ui_label(scr, 0, 0, ui_disp_w() - 24, &lv_font_montserrat_14, p.text,
                               "Do not unplug power");
        lv_obj_set_style_text_align(w, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(w, LV_ALIGN_CENTER, 0, 68);
    }
    if (pct > 100U) pct = 100U;
    ui_bar_set(s_mh_bar, pct);
    if (s_mh_pct) lv_label_set_text_fmt(s_mh_pct, "%u%%", (unsigned)pct);
    if (s_mh_msg && msg) ui_set_san(s_mh_msg, msg);
    lv_refr_now(NULL);
}

void rlp_app_ui_show_wiping(const char *msg) {
    ui_clear_refs();
    ui_palette_t p = ui_pal();
    lv_obj_t *scr = lv_scr_act();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(p.bg), 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = ui_label(scr, 0, 0, ui_disp_w() - 16, &lv_font_montserrat_20, p.text, "Wiping...");
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(t, LV_ALIGN_CENTER, 0, -16);

    lv_obj_t *s = ui_label(scr, 0, 0, ui_disp_w() - 24, &lv_font_montserrat_12, p.muted,
                           msg ? msg : "Do not unplug power");
    lv_obj_set_style_text_align(s, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s, LV_ALIGN_CENTER, 0, 16);
    lv_refr_now(NULL);
}

void rlp_app_ui_show_wipe_error(const char *msg) {
    s_wipe_failed = true;
    ui_clear_refs();
    ui_palette_t p = ui_pal();
    lv_obj_t *scr = lv_scr_act();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(p.bg), 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = ui_label(scr, 0, 0, ui_disp_w() - 16, &lv_font_montserrat_20, p.text,
                           msg ? "Not completed" : "Update incomplete");
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(t, LV_ALIGN_CENTER, 0, -36);

    lv_obj_t *s = ui_label(scr, 0, 0, ui_disp_w() - 32, &lv_font_montserrat_12, p.muted,
                           msg ? msg : "Please restart.");
    lv_label_set_long_mode(s, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s, LV_ALIGN_CENTER, 0, 4);

    ui_btn_danger(scr, (ui_disp_w() - 140) / 2, ui_disp_h() - 60, 140, 44,
                  "Restart", on_sys_reboot, NULL);
    lv_refr_now(NULL);
}

/* Recovery and safe mode have no Home screen. */
rlp_view_t ui_home_view(void) {
    return rlp_sys_get_state() == RLP_SYS_RUNNING ? RLP_VIEW_HOME : RLP_VIEW_RECOVERY;
}

/* =========================================================================
 * DISPATCH & TICK LOOP
 * ========================================================================= */
void ui_open_view(rlp_view_t v) {
    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    const bool force_cover = (dst.grace || dst.locked) && !(v == RLP_VIEW_DESTRUCT && ui_destruct_in_cover());
    if (force_cover) {
        v = RLP_VIEW_DESTRUCT;
        ui_destruct_enter_cover();
    } else if (v == RLP_VIEW_DESTRUCT && g_view != v && !ui_at_board()) {
        return;
    }
    if (!force_cover) {
        v = ui_vault_redirect(v);
        if (v == RLP_VIEW_VAULT && g_view != v && !ui_at_board()) return;
    }
    rlp_view_t prev = g_view;
    if (v != prev) {
        ui_apps_on_leave(prev, v);
        if (lv_tick_get() - s_toast_at > 300U) s_toast[0] = '\0';
    }
    g_view = v;
    if (!force_cover) {
        ui_apps_on_enter(v, prev);
        ui_cfg_on_enter(v, prev);
    }

    switch (v) {
        case RLP_VIEW_HOME:           ui_render_home(); break;
        case RLP_VIEW_APPS:           ui_render_apps(); break;
        case RLP_VIEW_APP_DETAIL:     ui_render_app_detail(); break;
        case RLP_VIEW_GET_APPS:       ui_render_get_apps(); break;
        case RLP_VIEW_GET_APP_DETAIL: ui_render_get_app_detail(); break;
        case RLP_VIEW_GET_APP_INFO:   ui_render_get_app_info(); break;
        case RLP_VIEW_APP_MANAGE:     ui_render_app_manage(); break;
        case RLP_VIEW_FILES:          ui_render_files(); break;
        case RLP_VIEW_FILE_SHEET:     ui_render_file_sheet(); break;
        case RLP_VIEW_INSTALL:        ui_render_install(); break;
        case RLP_VIEW_DOWNLOADS:      ui_render_downloads(); break;
        case RLP_VIEW_SETTINGS:       ui_render_settings(); break;
        case RLP_VIEW_WIFI:           ui_render_wifi(); break;
        case RLP_VIEW_WEB_ACCESS:     ui_render_web_access(); break;
        case RLP_VIEW_HOTSPOT:        ui_render_hotspot(); break;
        case RLP_VIEW_PRIVACY:        ui_render_privacy(); break;
        case RLP_VIEW_DISPLAY:        ui_render_display(); break;
        case RLP_VIEW_STARTUP:        ui_render_startup(); break;
        case RLP_VIEW_APP_SPACE:      ui_render_app_space(); break;
        case RLP_VIEW_DATA_SIZE:      ui_render_data_size(); break;
        case RLP_VIEW_UPDATE:         ui_render_update(); break;
        case RLP_VIEW_UPDATE_PROMPT:  ui_render_update_prompt(); break;
        case RLP_VIEW_UPDATE_NO_KEY:  ui_render_update_no_key(); break;
        case RLP_VIEW_RELEASE_NOTES:  ui_render_release_notes(); break;
        case RLP_VIEW_RELEASES:       ui_render_releases(); break;
        case RLP_VIEW_ADVANCED:       ui_render_advanced(); break;
        case RLP_VIEW_LOGS:           ui_render_logs(); break;
        case RLP_VIEW_SYS_INFO:       ui_render_sys_info(); break;
        case RLP_VIEW_PIN:            ui_render_pin(); break;
        case RLP_VIEW_REPO:           ui_render_repo(); break;
        case RLP_VIEW_FLASH_LAYOUT:   ui_render_flash_layout(); break;
        case RLP_VIEW_CFG_BACKUP:     ui_render_cfg_backup(); break;
        case RLP_VIEW_RECOVERY:       ui_render_recovery(); break;
        case RLP_VIEW_CLOCK:          ui_render_clock(); break;
        case RLP_VIEW_DESTRUCT:       ui_render_destruct(); break;
        case RLP_VIEW_VAULT:          ui_render_vault(); break;
        case RLP_VIEW_CRASH:          ui_render_crash(); break;
    }
    if (prev == RLP_VIEW_VAULT && v != prev) ui_vault_left();
}

void ui_apply_display_cfg(void) {
    const rlp_config_t *cfg = rlp_cfg_get();
    rlp_lcd_set_rotation(cfg->rotation);
    lv_disp_t *disp = lv_disp_get_default();
    if (disp && disp->driver->hor_res != rlp_lcd_width()) {
        disp->driver->hor_res = (lv_coord_t)rlp_lcd_width();
        disp->driver->ver_res = (lv_coord_t)rlp_lcd_height();
        lv_disp_drv_update(disp, disp->driver);
    }
    rlp_touch_set_transform(cfg->touch_cal, cfg->touch_invert_x != 0U,
                            cfg->touch_invert_y != 0U, cfg->touch_swap_xy != 0U);
}

void rlp_app_ui_request_refresh(void) { g_refresh_view = true; }
void rlp_app_ui_request_display_sync(void) { s_sync_display = true; g_refresh_view = true; }

void rlp_app_ui_show_home(void) {
    s_last_act_ms = lv_tick_get();
    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    if (!s_auto_checked) {
        s_auto_checked = true;
        /* RESET and a power cut look the same, so the countdown runs after both. */
        uint32_t delay_s = rlp_pref_get(RLP_PREF_AUTOSTART);
        /* An armed dead man's switch needs the launcher to run until the clock is set. */
        const bool switch_waits = dst.days > 0U && !dst.clock_set;
        if (!dst.grace && !dst.locked && !switch_waits && delay_s > 0U && rlp_update_get_status()->cold_start &&
            ui_get_installed_app_display(g_ui_app_name, sizeof(g_ui_app_name))) {
            g_autostart_active = true;
            g_autostart_left = (delay_s > 60U) ? 60U : (uint8_t)delay_s;
            g_autostart_tick_ms = lv_tick_get();
        }
        ui_open_view(RLP_VIEW_HOME);
        if (!dst.grace && !dst.locked) {
            bool app = false;
            if (rlp_storage_get_info()->restore_cut) ui_show_toast("Restore was cut off. Do it again");
            else if (rlp_crash_new(&app)) ui_show_toast(app ? "App stopped: see Advanced > Last crash" : "It crashed: see Advanced > Last crash");
            else if (rlp_update_get_status()->app_crashed) ui_show_toast("App stopped: it kept crashing");
            else if (rlp_update_get_status()->load_err) ui_show_toast("App copy damaged. Install it again");
        }
        return;
    }
    ui_open_view(RLP_VIEW_HOME);
}

void rlp_app_ui_show_recovery(const char *reason) {
    snprintf(g_rec_reason, sizeof(g_rec_reason), "%s", reason ? reason : "Manual recovery");
    ui_open_view(RLP_VIEW_RECOVERY);
}

/* Display asleep: dark, or the idle eye. */
static bool s_idle_eye = false;
static bool screen_asleep(void) { return s_idle_eye || rlp_lcd_is_sleeping(); }

static void screen_wake(void) {
    if (s_idle_eye) {
        s_idle_eye = false;
        rlp_ui_idle_eye_end();
    }
    if (rlp_lcd_is_sleeping()) rlp_lcd_set_sleep(false);
    rlp_lcd_set_brightness(rlp_cfg_get()->brightness);
    lv_obj_invalidate(lv_scr_act());
}

static bool hides_password(const lv_obj_t *ta) {
    return ta && lv_textarea_get_password_mode(ta) && lv_textarea_get_text(ta)[0] != '\0';
}

rlp_live_state_t ui_live_state(void) {
    if (screen_asleep()) return RLP_LIVE_ASLEEP;
    /* The last typed character of a password is readable for a moment */
    if (g_view == RLP_VIEW_DESTRUCT || g_view == RLP_VIEW_VAULT || hides_password(g_ta_a) || hides_password(g_ta_b) ||
        hides_password(g_ta_c) || hides_password(g_ta_d)) return RLP_LIVE_PRIVATE;
    return RLP_LIVE_ON;
}

static bool s_cover_grace = false; /* Which of the two screens is shown: lock or countdown */

static void screen_sleep(void) {
    s_dimmed = false;
    /* The lock screen comes first, so that waking up never shows the old picture. */
    rlp_destruct_screen_off();
    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    if (dst.locked && !(g_view == RLP_VIEW_DESTRUCT && ui_destruct_in_cover())) {
        s_cover_grace = false;
        ui_destruct_enter_cover();
        ui_open_view(RLP_VIEW_DESTRUCT);
        lv_refr_now(NULL);
    }
    s_idle_eye = rlp_pref_get(RLP_PREF_IDLE_EYE) != 0U && !rlp_dl_busy() && rlp_ui_idle_eye_begin();
    if (!s_idle_eye) rlp_lcd_set_sleep(true);
}

/* The self-destruct, lock and vault screens only listen to the board itself. */
bool ui_live_input_ok(void) { return g_view != RLP_VIEW_DESTRUCT && g_view != RLP_VIEW_VAULT; }

bool ui_screen_asleep(void) { return screen_asleep(); }

static lv_obj_t *open_field(void) {
    return g_kb && !lv_obj_has_flag(g_kb, LV_OBJ_FLAG_HIDDEN) ? lv_keyboard_get_textarea(g_kb) : NULL;
}

bool ui_text_open(void) { return open_field() != NULL; }

static void type_key(uint8_t key, bool web) {
    if (screen_asleep()) {
        screen_wake();
        ui_note_activity();
        return;
    }
    ui_note_activity();
    ui_autostart_cancel();
    if (web && !ui_live_input_ok()) return;
    const bool kb = g_kb && !lv_obj_has_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    if (key == 27U) {
        if (kb) lv_event_send(g_kb, LV_EVENT_CANCEL, NULL);
        else on_back(NULL);
        return;
    }
    lv_obj_t *ta = open_field();
    if (!ta) return;
    if (key == 13U) lv_event_send(g_kb, LV_EVENT_READY, NULL);
    else if (key == 8U) lv_textarea_del_char(ta);
    else lv_textarea_add_char(ta, key);
}

void ui_live_key(uint8_t key) { type_key(key, true); }
void ui_key(uint8_t key) { type_key(key, false); }

static bool any_job_busy(void) {
    rlp_gh_status_t gs;
    rlp_gh_get_status(&gs);
    rlp_fm_status_t fms;
    rlp_fm_get_status(&fms);
    rlp_data_status_t ds;
    rlp_data_get_status(&ds);
    return rlp_inst_is_busy() || rlp_launcher_bkp_is_restoring() ||
           gs.downloading || fms.busy || ds.busy || rlp_vault_job_busy();
}

static void create_wake_guard(void) {
    /* LVGL may already have seen this touch: its release must not press a button. */
    lv_indev_t *in = lv_indev_get_next(NULL);
    if (in) lv_indev_wait_release(in);
    if (s_wake_guard && lv_obj_is_valid(s_wake_guard)) return;
    s_wake_guard = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_wake_guard, lv_pct(100), lv_pct(100));
    lv_obj_set_pos(s_wake_guard, 0, 0);
    lv_obj_set_style_bg_opa(s_wake_guard, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_wake_guard, 0, 0);
    lv_obj_add_flag(s_wake_guard, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_wake_guard, LV_OBJ_FLAG_SCROLLABLE);
}

static void remove_wake_guard(void) {
    if (s_wake_guard && lv_obj_is_valid(s_wake_guard)) {
        lv_obj_del(s_wake_guard);
    }
    s_wake_guard = NULL;
}

void rlp_app_ui_tick(void) {
    if (s_wipe_failed) return;
    if (rlp_vault_leaving()) {
        ui_vault_leave();
        return;
    }
    uint32_t now = lv_tick_get();

    /* Touch tracking for sleep, wake-swallow and autostart cancel. */
    bool touched = rlp_touch_is_down() || rlp_live_is_down() || rlp_pad_is_down();
    /* LVGL sees a touch before this function does. So the guard is there as long as the display is off. */
    if (!s_wake_eat_touch) {
        if (!screen_asleep()) remove_wake_guard();
        else if (!s_wake_guard) create_wake_guard();
    }
    if (s_wake_eat_touch) {
        if (!touched) {
            if (s_wake_release_ms == 0U) s_wake_release_ms = now;
            if ((uint32_t)(now - s_wake_release_ms) >= 120U) {
                s_wake_eat_touch = false;
                s_wake_release_ms = 0U;
                remove_wake_guard();
            }
        } else {
            s_wake_release_ms = 0U;
        }
    } else if (touched && !s_prev_touch_down) {
        if (screen_asleep()) {
            screen_wake();
            s_wake_eat_touch = true;
            s_wake_release_ms = 0U;
            create_wake_guard();
            s_last_act_ms = now;
            s_dimmed = false;
        } else {
            ui_note_activity();
            if (g_autostart_active) {
                ui_autostart_cancel();
            }
        }
    }
    s_prev_touch_down = touched;

    /* Physical BOOT button wakes display or starts calibration after 3 s hold. */
    bool btn_down = rlp_hw_boot_btn_pressed();
    if (screen_asleep() && btn_down) {
        screen_wake();
        s_last_act_ms = now;
        s_dimmed = false;
        s_boot_held = true;
        s_boot_hold_blocked = true;
    } else if (rlp_pad_has_button()) {
        s_boot_held = false;
        s_boot_hold_blocked = false;
    } else if (!btn_down) {
        /* A short press is the off switch of the display, and so the quick way to lock it. */
        if (s_boot_held && !s_boot_hold_blocked && (uint32_t)(now - s_boot_hold_start) < 1000U &&
            !g_autostart_active && !any_job_busy() && rlp_sys_get_state() == RLP_SYS_RUNNING && !screen_asleep()) {
            rlp_destruct_status_t dst_s;
            rlp_destruct_get(&dst_s);
            if (!dst_s.grace) screen_sleep();
        }
        s_boot_held = false;
        s_boot_hold_blocked = false;
    } else if (!screen_asleep() && rlp_sys_get_state() == RLP_SYS_RUNNING) {
        if (!s_boot_held) {
            s_boot_held = true;
            s_boot_hold_start = now;
        } else if (!s_boot_hold_blocked && (uint32_t)(now - s_boot_hold_start) >= 3000U) {
            rlp_destruct_status_t dst_b;
            rlp_destruct_get(&dst_b);
            if (!any_job_busy() && !dst_b.grace) {
                s_boot_hold_blocked = true;
                g_need_cal = true;
            }
        }
    }

    if (g_need_cal) {
        g_need_cal = false;
        rlp_touch_calibrate_and_save();
        s_boot_held = rlp_hw_boot_btn_pressed();
        s_boot_hold_blocked = s_boot_held;
        lv_obj_invalidate(lv_scr_act());
        ui_open_view(g_view);
        return;
    }

    if (g_need_wipe) {
        g_need_wipe = false;
        esp_err_t err = rlp_sys_wipe_device();
        if (err == ESP_ERR_INVALID_STATE) {
            ui_show_toast("Wait for current job");
        }
        return;
    }

    if (g_need_format) {
        g_need_format = false;
        if (rlp_sys_format_card() == ESP_ERR_INVALID_STATE) ui_show_toast("Wait for current job");
        return;
    }

    if (g_autostart_active && (uint32_t)(now - g_autostart_tick_ms) >= 1000U) {
        g_autostart_tick_ms = now;
        if (g_autostart_left <= 1U) {
            g_autostart_active = false;
            ui_launch_installed_app();
            return;
        }
        g_autostart_left--;
        if (g_view != RLP_VIEW_VAULT) g_refresh_view = true; /* It shows the time itself */
    }

    if (s_sync_display) {
        s_sync_display = false;
        ui_apply_display_cfg();
        lv_obj_invalidate(lv_scr_act());
        g_refresh_view = true;
    }

    if (g_refresh_view) {
        g_refresh_view = false;
        ui_open_view(g_view);
    }

    if (s_arm_btn && (int32_t)(s_arm_until - now) <= 0) {
        ui_disarm_confirm();
    }

    if (s_toast[0] != '\0' && (int32_t)(s_toast_until - now) <= 0) {
        s_toast[0] = '\0';
        sync_toast_ui();
    }

    /* Fast progress updates (install, file job, catalog polling) */
    if ((uint32_t)(now - s_last_tick) < 500U) return;
    s_last_tick = now;

    /* Self-destruct execution and grace-period countdown lock */
    if (rlp_destruct_poll()) {
        rlp_destruct_status_t ds_run;
        rlp_destruct_get(&ds_run);
        esp_err_t derr = rlp_sys_self_destruct(ds_run.decoy, ds_run.card, ds_run.disable);
        if (derr != ESP_OK && derr != ESP_ERR_INVALID_STATE) {
            ui_show_toast("Erase failed");
        }
    }
    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    /* The web page can switch the display off, too. */
    static bool s_was_asleep = false;
    const bool asleep = screen_asleep();
    if (asleep && !s_was_asleep) {
        rlp_destruct_screen_off();
        rlp_destruct_get(&dst);
    }
    s_was_asleep = asleep;
    if (dst.grace || dst.locked) {
        if (dst.grace) {
            if (screen_asleep()) {
                screen_wake();
            }
            ui_note_activity();
        }
        g_autostart_active = false;
        if (!(g_view == RLP_VIEW_DESTRUCT && ui_destruct_in_cover()) || s_cover_grace != dst.grace) {
            s_cover_grace = dst.grace;
            ui_destruct_enter_cover();
            ui_open_view(RLP_VIEW_DESTRUCT);
        } else if (dst.grace) {
            static uint32_t s_grace_upd_ms = 0;
            if ((uint32_t)(now - s_grace_upd_ms) >= 1000U) {
                s_grace_upd_ms = now;
                ui_destruct_update_grace(dst.grace_s, dst.dead_lock);
            }
        }
    } else if (g_view == RLP_VIEW_DESTRUCT && ui_destruct_in_cover()) {
        ui_show_toast(s_cover_grace ? "Checked in" : "Unlocked");
        ui_open_view(ui_home_view());
    }

    ui_vault_tick(any_job_busy() || rlp_dl_busy() || rlp_launcher_bkp_is_busy());

    /* Display sleep: dim at timeout, switch backlight off 5 s later. */
    uint8_t timeout_s = rlp_cfg_get()->sleep_timeout_s;
    bool busy = any_job_busy();
    if (s_idle_eye) {
        if (busy || dst.grace) {
            screen_wake();
        } else if (rlp_dl_busy()) { /* Downloads need the memory */
            s_idle_eye = false;
            rlp_lcd_set_sleep(true);
            rlp_ui_idle_eye_end();
        } else {
            rlp_ui_idle_eye_frame();
        }
    }
    if (busy || g_autostart_active || g_view == RLP_VIEW_CLOCK || dst.grace) {
        ui_note_activity();
    } else if (timeout_s > 0U && !screen_asleep() && rlp_sys_get_state() == RLP_SYS_RUNNING) {
        uint32_t idle_ms = (uint32_t)(now - s_last_act_ms);
        uint32_t dim_ms = (uint32_t)timeout_s * 1000U;
        if (idle_ms >= dim_ms + 5000U) {
            screen_sleep();
        } else if (idle_ms >= dim_ms && !s_dimmed) {
            s_dimmed = true;
            uint8_t dim_b = (uint8_t)(rlp_cfg_get()->brightness / 5U);
            if (dim_b < 15U) dim_b = 15U;
            rlp_lcd_set_brightness(dim_b);
        }
    }

    /* Web access & hotspot lifecycle (pause HTTPS web server during launcher download). */
    rlp_gh_status_t gs;
    rlp_gh_get_status(&gs);
    if (!gs.downloading) s_dl_ticks = 0;
    else if (s_dl_ticks < 4) s_dl_ticks++;

    bool web_en = (rlp_cfg_get()->web_ui_enabled != 0);
    bool want_hs = web_en && (rlp_pref_get(RLP_PREF_HOTSPOT) != 0);
    if (want_hs && !s_hs_active) {
        if (rlp_net_hotspot_start() == ESP_OK) s_hs_active = true;
    } else if (!want_hs && s_hs_active) {
        rlp_net_hotspot_stop();
        s_hs_active = false;
    }
    /* A download needs the memory of the web server. */
    rlp_inst_status_t is;
    rlp_inst_get_status(&is);
    bool want_web = web_en && (s_hs_active || rlp_net_is_connected()) && (s_dl_ticks < 4) &&
                    !(is.busy && is.src == RLP_INST_SRC_URL) && !rlp_dl_needs_web_memory() &&
                    !rlp_http_wants_web_off();
    if (want_web && !rlp_web_is_running()) rlp_web_start();
    else if (!want_web && rlp_web_is_running()) rlp_web_stop();

    /* Auto-switch to Install progress when any installer job starts (including Web UI). */
    bool inst_busy = rlp_inst_is_busy();
    bool bkp_rest = rlp_launcher_bkp_is_restoring();
    if ((inst_busy || bkp_rest) && g_view != RLP_VIEW_INSTALL && !dst.grace && !dst.locked) {
        g_was_inst_busy = inst_busy;
        g_was_bkp_restoring = bkp_rest;
        ui_open_view(RLP_VIEW_INSTALL);
        return;
    }

    ui_apps_tick_fast();

    if (g_was_scanning && !rlp_net_is_scanning()) {
        g_was_scanning = false;
        if (g_view == RLP_VIEW_WIFI) ui_open_view(RLP_VIEW_WIFI);
    }

    if (g_was_gh_busy && !gs.busy &&
        (g_view == RLP_VIEW_UPDATE || g_view == RLP_VIEW_REPO || g_view == RLP_VIEW_RELEASES)) {
        ui_open_view(g_view);
    }
    g_was_gh_busy = gs.busy;

    if (g_prog_bar && gs.downloading && g_view == RLP_VIEW_UPDATE) {
        ui_bar_set(g_prog_bar, gs.download_pct);
        if (g_prog_pct) lv_label_set_text_fmt(g_prog_pct, "%u%%", (unsigned)gs.download_pct);
    }
    if (g_was_dl && !gs.downloading && g_view == RLP_VIEW_UPDATE) {
        g_was_dl = false;
        ui_open_view(RLP_VIEW_UPDATE);
    } else {
        g_was_dl = gs.downloading;
    }

    rlp_data_status_t ds;
    rlp_data_get_status(&ds);
    if (g_view == RLP_VIEW_APP_SPACE) {
        if (ds.busy && g_prog_bar) {
            ui_bar_set(g_prog_bar, ds.pct);
            if (g_prog_pct) lv_label_set_text_fmt(g_prog_pct, "%u%%", (unsigned)ds.pct);
            if (g_prog_msg && ds.msg[0]) ui_set_san(g_prog_msg, ds.msg);
        } else if (g_was_data_busy != ds.busy) {
            if (ds.msg[0]) ui_show_toast(ds.msg);
            ui_open_view(RLP_VIEW_APP_SPACE);
        }
    }
    g_was_data_busy = ds.busy;

    if (gs.prompt_pending && g_view == RLP_VIEW_HOME && !g_autostart_active && !inst_busy && !bkp_rest && !dst.grace && !dst.locked) {
        ui_open_view(RLP_VIEW_UPDATE_PROMPT);
    }

    if ((++s_slow_ticks & 1U) == 0U) {
        rlp_http_stream_watch();
        rlp_dl_tick();
        if (!inst_busy && !rlp_dl_busy() && !rlp_upd_busy() && s_slow_ticks % 20U == 0U) rlp_launcher_bkp_resume();
        if (!inst_busy && !bkp_rest && !gs.downloading && !dst.grace && !dst.locked) rlp_inst_bring_back();
        ui_cfg_update_live();
    }
    ui_update_hdr_wifi();
}
