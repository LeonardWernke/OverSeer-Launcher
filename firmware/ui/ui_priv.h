#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_ui.h"
#include "app_manager/app_catalog.h"
#include "app_manager/app_data.h"
#include "app_manager/app_download.h"
#include "app_manager/app_install.h"
#include "app_manager/app_prefs.h"
#include "app_manager/app_space.h"
#include "app_manager/app_updates.h"
#include "app_manager/sd_files.h"
#include "configuration_manager/configuration_manager.h"
#include "esp_err.h"
#include "github_manager/github_manager.h"
#include "live_view.h"
#include "lvgl.h"
#include "storage_manager/launcher_backup.h"
#include "storage_manager/sd_firmware.h"
#include "update_manager/update_manager.h"

#define UI_GAP        6
#define UI_PAD        8
#define UI_PER_STD    3U
#define UI_PER_BIG    2U
#define UI_PER_MAX    4U    /* Upright screens show one row more */
#define UI_DANGER_BG  0x991B1BU
#define UI_DANGER_FG  0xFFFFFFU
#define UI_WHITE      0xFFFFFFU
#define UI_FONT_S     (ui_is_big() ? &lv_font_montserrat_14 : &lv_font_montserrat_12) /* Large buttons bring large text */

typedef struct {
    const char *name;
    uint32_t bg;
    uint32_t surface;
    uint32_t accent;
    uint32_t text;
    uint32_t muted;
    uint32_t border;
    uint32_t accent_fg;
    uint32_t line;      /* Edge of controls: 3:1 or more, as on the web page. Set by ui_pal() */
} ui_palette_t;

typedef struct {
    char     title[40];
    char     sub[64];
    char     tag[20];
    bool     accent_tag;
    bool     danger_tag;
    bool     has_letter;
    char     letter;
    uint32_t letter_bg;
} ui_row_t;

/* Shared UI scratch buffers (single-threaded main task, keeps stack frames small). */
extern char g_ui_fmt[512];
extern char g_ui_san[512];
extern char g_ui_app_name[RLP_INST_NAME_MAX + 1U];
extern rlp_gh_release_t g_ui_rel;

/* Dynamic widgets cleared on every screen rebuild. */
extern lv_obj_t *g_hdr_wifi;
extern lv_obj_t *g_dyn_lbl;
extern lv_obj_t *g_dyn_sub;
extern lv_obj_t *g_dyn_sub2;
extern lv_obj_t *g_dyn_extra;
extern lv_obj_t *g_bl_lbl;
extern lv_obj_t *g_prog_bar;
extern lv_obj_t *g_prog_pct;
extern lv_obj_t *g_prog_msg;
extern lv_obj_t *g_prog_kb;
extern lv_obj_t *g_kb;
extern lv_obj_t *g_ta_a;
extern lv_obj_t *g_ta_b;
extern lv_obj_t *g_ta_c;
extern lv_obj_t *g_ta_d;

/* Cross-module state flags */
extern rlp_view_t g_view;
extern rlp_view_t g_back_view;
extern bool       g_refresh_view;
extern bool       g_need_cal;
extern bool       g_need_wipe;
extern bool       g_need_format;
extern bool       g_was_scanning;
extern bool       g_was_gh_busy;
extern bool       g_was_dl;
extern bool       g_was_inst_busy;
extern bool       g_was_fm_busy;
extern bool       g_was_data_busy;
extern bool       g_was_bkp_restoring;
extern bool       g_autostart_active;
extern uint8_t    g_autostart_left;
extern uint32_t   g_autostart_tick_ms;
extern char       g_rec_reason[64];
extern char       g_note_title[40];
extern char       g_note_body[256];
extern char       g_last_inst_msg[80];
extern bool       g_last_inst_ok;
extern char       g_last_inst_name[RLP_INST_NAME_MAX + 1U];

/* Core helpers (app_ui.c) */
const ui_palette_t *ui_presets(size_t *out_count);
int                 ui_preset_idx(void); /* -1: own colours from the web page */
ui_palette_t        ui_pal(void);
bool                ui_is_big(void);
lv_coord_t          ui_btn_h(void);
lv_coord_t          ui_hdr_h(void);
uint8_t             ui_per_page(void);
bool                ui_is_tall(void); /* Upright: 240 wide */
lv_coord_t          ui_disp_w(void);
lv_coord_t          ui_disp_h(void);
uint32_t            ui_mix_rgb(uint32_t a, uint32_t b, uint8_t pct_b);
char                ui_ascii_upper(char c);
char                ui_ascii_lower(char c);
int                 ui_str_cmp_ci(const char *a, const char *b);
void                ui_format_friendly_name(const char *src, char *out, size_t out_sz);
uint32_t            ui_letter_color(const char *name);
void                ui_set_san(lv_obj_t *lbl, const char *txt);
void                ui_set_san_fmt(lv_obj_t *lbl, const char *fmt, ...)
                        __attribute__((format(printf, 2, 3)));
void                ui_one_line(lv_obj_t *lbl, const lv_font_t *font);
void                ui_note(lv_obj_t *lbl); /* Small text: one line, two lines upright */
void                ui_open_view(rlp_view_t v);
void                ui_show_toast(const char *msg);
void                ui_disarm_confirm(void);
bool                ui_confirm_tap(lv_event_t *e, uint32_t orig_bg, uint32_t orig_fg,
                                   const char *confirm_txt, const char *toast_msg);
void                ui_note_activity(void);
void                ui_sleep_now(void);
void                ui_calibrate_soon(void);
void                ui_apply_display_cfg(void);
void                ui_autostart_cancel(void);
void                ui_update_hdr_wifi(void);
bool                ui_get_installed_app_display(char *out, size_t out_sz);
void                ui_launch_installed_app(void);
void                ui_clear_refs(void);

/* Shared UI building blocks (app_ui.c) */
lv_obj_t *ui_frame(const char *title, rlp_view_t back_to, bool show_back,
                   lv_coord_t *out_cw, lv_coord_t *out_ch);
lv_obj_t *ui_panel(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                   lv_coord_t w, lv_coord_t h, const ui_palette_t *p);
lv_obj_t *ui_btn(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                 lv_coord_t w, lv_coord_t h, uint32_t bg, uint32_t fg,
                 const char *txt, lv_event_cb_t cb, void *ud);
lv_obj_t *ui_btn_accent(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                        lv_coord_t w, lv_coord_t h, const char *txt,
                        lv_event_cb_t cb, void *ud);
lv_obj_t *ui_btn_surface(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                         lv_coord_t w, lv_coord_t h, const char *txt,
                         lv_event_cb_t cb, void *ud);
lv_obj_t *ui_btn_danger(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                        lv_coord_t w, lv_coord_t h, const char *txt,
                        lv_event_cb_t cb, void *ud);
lv_obj_t *ui_label(lv_obj_t *par, lv_coord_t x, lv_coord_t y, lv_coord_t w,
                   const lv_font_t *font, uint32_t col, const char *txt);
lv_obj_t *ui_letter_sq(lv_obj_t *par, lv_coord_t sz, char ch, uint32_t bg);
void ui_field_set(lv_obj_t *ta, const char *txt);
lv_obj_t *ui_row_btn(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                     lv_coord_t w, lv_coord_t h, const ui_row_t *r,
                     lv_event_cb_t cb, void *ud);
lv_obj_t *ui_value_row(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                       lv_coord_t w, lv_coord_t h, const char *name,
                       const char *val, lv_event_cb_t cb, void *ud);
void      ui_pager(lv_obj_t *par, lv_coord_t y, lv_coord_t w,
                   uint16_t page, uint16_t n_pages,
                   lv_event_cb_t on_prev, lv_event_cb_t on_next,
                   const char *extra_txt, lv_event_cb_t on_extra,
                   bool extra_accent);
void      ui_empty_state(lv_obj_t *par, lv_coord_t y, lv_coord_t w, lv_coord_t h,
                         const char *msg, const char *btn_txt,
                         lv_event_cb_t cb, void *ud);
void      ui_progress_card(lv_obj_t *par, lv_coord_t w, lv_coord_t h,
                           const char *name, const char *msg, uint8_t pct,
                           uint32_t done_kb, uint32_t total_kb,
                           const char *hint, const char *btn_txt,
                           lv_event_cb_t on_btn, bool btn_danger);
lv_obj_t *ui_input(lv_obj_t *par, lv_coord_t x, lv_coord_t y,
                   lv_coord_t w, lv_coord_t h, const char *placeholder,
                   const char *initial, bool password);
lv_obj_t *ui_attach_kb(bool numeric, lv_event_cb_t on_ready, lv_event_cb_t on_cancel);
/* ASCII accents: a "[###---]" bar w pixels wide, and its update. */
lv_obj_t *ui_bar(lv_obj_t *par, lv_coord_t x, lv_coord_t y, lv_coord_t w, unsigned pct);
void      ui_bar_set(lv_obj_t *bar, unsigned pct);
void      ui_style_slider(lv_obj_t *sl, const ui_palette_t *p);
void      ui_disable_btn(lv_obj_t *b);
void      ui_on_nav(lv_event_t *e);
void      ui_on_kb_done(lv_event_t *e);
void      ui_on_ta_focus(lv_event_t *e);

/* Screen renderers & lifecycle hooks (ui_apps.c) */
void ui_apps_on_enter(rlp_view_t v, rlp_view_t prev);
void ui_apps_on_leave(rlp_view_t prev, rlp_view_t next);
void ui_apps_tick_fast(void);
void ui_render_home(void);
void ui_render_apps(void);
void ui_render_app_detail(void);
void ui_render_app_options(void);
void ui_render_get_apps(void);
void ui_render_get_app_detail(void);
void ui_render_get_app_info(void);
void ui_render_app_manage(void);
void ui_render_files(void);
void ui_render_file_sheet(void);
void ui_render_install(void);
void ui_render_downloads(void);

/* Screen renderers & helpers (ui_cfg.c) */
void ui_cfg_on_enter(rlp_view_t v, rlp_view_t prev);
void ui_cfg_update_live(void);
void ui_render_settings(void);
void ui_render_wifi(void);
void ui_render_web_access(void);
void ui_render_hotspot(void);
void ui_render_privacy(void);
void ui_render_display(void);
void ui_render_clock(void);
void ui_render_startup(void);
void ui_render_app_space(void);
void ui_render_data_size(void);
void ui_render_update(void);
void ui_render_update_prompt(void);
void ui_render_update_no_key(void);
void ui_render_release_notes(void);
void ui_render_releases(void);
/* Pages of the settings */
enum { UI_GROUP_CONNECTION = 0, UI_GROUP_SCREEN, UI_GROUP_APPS, UI_GROUP_START, UI_GROUP_SECURITY, UI_GROUP_SYSTEM,
       UI_GROUP_HUB, /* So many are on the first page */
       UI_GROUP_ACCESS = UI_GROUP_HUB, UI_GROUP_REMOTE, UI_GROUP_SETUP, UI_GROUP_START_MENU, UI_GROUP_COUNT };
void ui_open_group(uint8_t group);
bool ui_group_back(void);
void ui_render_group(void);
void ui_render_selftest(void);
void ui_render_logs(void);
void ui_render_sys_info(void);
void ui_render_pin(void);
void ui_render_repo(void);
void ui_render_flash_layout(void);
void ui_render_cfg_backup(void);
void ui_render_crash(void);
void ui_render_recovery(void);
void ui_render_destruct(void);
void ui_destruct_fmt_left(char *out, size_t cap, uint32_t left_min);
/* The countdown and the lock screen cover everything until the code is entered. */
void ui_destruct_enter_cover(void);
bool ui_destruct_in_cover(void);
bool ui_destruct_handle_back(void);
void ui_destruct_update_grace(uint32_t grace_s, bool lock);

/* Vault (ui_vault.c) */
void       ui_render_vault(void);
rlp_view_t ui_vault_redirect(rlp_view_t v); /* Locked: the passphrase comes before what needs the secrets */
bool       ui_vault_handle_back(void);
void       ui_vault_left(void);
void       ui_vault_leave(void);
void       ui_vault_tick(bool busy);
void       ui_vault_backup(lv_event_t *e);  /* All settings to an encrypted file on the card, and back */
void       ui_vault_restore(lv_event_t *e);
void       ui_vault_file_key(void);  /* The key for files on the card, and its code to write down */
void       ui_vault_old_launcher(bool rollback); /* Refused: warns, and offers to turn the vault off */

/* Another board (ui_peer.c) */
void ui_render_peer(void);
void ui_peer_tick(void);

/* Files from GitHub (ui_find.c) */
void ui_render_find(void);
bool ui_find_back(void);
void ui_find_left(void); /* Frees what it holds */
void ui_find_tick(void);

/* Files over USB (ui_usb.c) */
void ui_render_usb(void);
bool ui_usb_back(void);
void ui_usb_tick(void);
void ui_peer_send(const char *path); /* Signs in first if needed */

/* False, with a message, when the tap came from the web page. For whatever the web page must not do. */
bool ui_at_board(void);
rlp_view_t ui_home_view(void);
/* For the live screen, see live_view.h */
rlp_live_state_t ui_live_state(void);
bool ui_live_input_ok(void);
void ui_live_key(uint8_t key);
/* The same from a keyboard at the board itself */
void ui_key(uint8_t key);
/* A text field and its keyboard are open */
bool ui_text_open(void);
bool ui_screen_asleep(void);
