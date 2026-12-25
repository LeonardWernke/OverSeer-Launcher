/* Screens of the vault: the passphrase at the start, and Advanced > Secrets vault. */
#include "ui_priv.h"

#include <stdio.h>
#include <string.h>
#include "mbedtls/platform_util.h"
#include "network_manager/network_manager.h"
#include "storage_manager/settings_file.h"
#include "storage_manager/storage_manager.h"
#include "system_manager/destruct.h"
#include "system_manager/system_manager.h"
#include "vault/vault_board.h"
#include "vault/card_file.h"
#include "vault/vault_extra.h"
#include "web_ui/web_server.h"

typedef enum {
    VM_MENU = 0, /* Locked: the passphrase */
    VM_CARD_FIRST, /* Old backups on the card, before turning on */
    VM_CARD,
    VM_SUGGEST, /* Words from the board */
    VM_NEW,
    VM_REPEAT,
    VM_OLD,
    VM_OFF,
    VM_DONE,
    VM_KEY,      /* The code of the key for files */
    VM_KEY_LAST, /* The same, before the vault is turned off */
    VM_KEY_IN,   /* Another code */
    VM_SF_CODE,  /* The code of a backup of all settings */
    VM_SF_IN,    /* The code for restoring one */
    VM_OLDER, /* A launcher without the vault is about to start */
} vm_t;

static vm_t     s_vm;
static bool     s_change;  /* VM_NEW and VM_REPEAT: for another passphrase, not for the first one */
static bool     s_words;   /* s_first holds words from the board */
static bool     s_rollback;
static bool     s_skipped;
static bool     s_show;
static uint32_t s_copies;
static uint8_t  s_sf_key[RLP_CF_KEY_LEN];
static char     s_old[RLP_VAULT_PASS_MAX + 2U], s_first[RLP_VAULT_PASS_MAX + 2U], s_in[RLP_VAULT_PASS_MAX + 2U];

static void forget_typed(void) {
    mbedtls_platform_zeroize(s_sf_key, sizeof(s_sf_key));
    mbedtls_platform_zeroize(s_old, sizeof(s_old));
    mbedtls_platform_zeroize(s_first, sizeof(s_first));
    mbedtls_platform_zeroize(s_in, sizeof(s_in));
    s_words = false;
}

/* LVGL has a memory of its own, with old copies of what was typed and shown. */
static void clean_lvgl(void) {
    void *b[48];
    size_t n = 0;
    lv_mem_monitor_t m;
    while (n < sizeof(b) / sizeof(b[0])) {
        lv_mem_monitor(&m);
        if (m.free_biggest_size < 16U) break;
        b[n] = lv_mem_alloc(m.free_biggest_size);
        if (!b[n]) break;
        mbedtls_platform_zeroize(b[n], m.free_biggest_size);
        n++;
    }
    while (n > 0U) lv_mem_free(b[--n]);
    mbedtls_platform_zeroize(g_ui_fmt, sizeof(g_ui_fmt));
    mbedtls_platform_zeroize(g_ui_san, sizeof(g_ui_san));
}

void ui_vault_left(void) {
    forget_typed();
    s_vm = VM_MENU;
    s_show = false;
    clean_lvgl();
}

/* The board starts an app in a moment. */
void ui_vault_leave(void) {
    static bool s_ready;
    if (s_ready) return;
    s_ready = true;
    ui_clear_refs();
    lv_obj_t *scr = lv_scr_act();
    lv_obj_clean(scr);
    lv_obj_t *l = ui_label(scr, 0, 0, ui_disp_w() - 24, &lv_font_montserrat_14, ui_pal().text,
                           "Starting. Press RESET to come back");
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, 0);
    lv_refr_now(NULL);
    forget_typed();
    clean_lvgl();
    rlp_vault_ui_clean();
}

rlp_view_t ui_vault_redirect(rlp_view_t v) {
    if (!rlp_vault_locked() || rlp_vault_leaving()) return v;
    if (v == RLP_VIEW_HOME && !s_skipped) return RLP_VIEW_VAULT;
    /* These need the secrets */
    return v == RLP_VIEW_WIFI || v == RLP_VIEW_WEB_ACCESS || v == RLP_VIEW_HOTSPOT || v == RLP_VIEW_PIN ||
           v == RLP_VIEW_REPO ? RLP_VIEW_VAULT : v;
}

static void go(vm_t m) {
    s_vm = m;
    s_show = false;
    ui_open_view(RLP_VIEW_VAULT);
}

/* The keyboard on the screen easily adds a space at the end. */
static const char *typed(void) {
    const char *t = g_ta_a ? lv_textarea_get_text(g_ta_a) : "";
    while (*t == ' ') t++;
    size_t n = strnlen(t, sizeof(s_in) - 1U);
    while (n > 0U && t[n - 1U] == ' ') n--;
    memcpy(s_in, t, n);
    s_in[n] = '\0';
    return s_in;
}

static void start(rlp_vault_job_t job, const char *a, const char *b) {
    const esp_err_t err = rlp_vault_job_start(job, a, b);
    forget_typed();
    if (err != ESP_OK) ui_show_toast(err == ESP_ERR_NO_MEM ? "Not enough memory. Try again" : "Wait for current job");
    ui_open_view(RLP_VIEW_VAULT);
}

/* Other words */
static void on_words(lv_event_t *e) {
    (void)e;
    s_words = rlp_vault_suggest(s_first, sizeof(s_first)) == ESP_OK;
    go(s_words ? VM_SUGGEST : VM_NEW);
}
static void on_words_use(lv_event_t *e) { (void)e; go(VM_REPEAT); }
static void on_words_own(lv_event_t *e) {
    (void)e;
    mbedtls_platform_zeroize(s_first, sizeof(s_first));
    s_words = false;
    go(VM_NEW);
}

/* Files made with the key that is replaced need its code again. */
static void take_key(lv_event_t *e, const char *t) {
    uint8_t key[RLP_CF_KEY_LEN], old[RLP_CF_KEY_LEN];
    if (!rlp_cf_code_read(t, key)) {
        ui_show_toast("Wrong code: check each sign");
        return;
    }
    const esp_err_t had = rlp_vault_file_key(old, false);
    const bool other = had != ESP_ERR_NOT_FOUND && (had != ESP_OK || memcmp(old, key, sizeof(key)) != 0);
    /* The key of the keyboard cannot ask twice, the button can. */
    if (!other || (lv_event_get_target(e) != g_kb &&
                   ui_confirm_tap(e, ui_pal().accent, ui_pal().accent_fg, "Sure?", "Replaces the key you have now"))) {
        const esp_err_t err = rlp_vault_set(RLP_SECRET_FILES, key, sizeof(key));
        forget_typed();
        ui_show_toast(err == ESP_OK ? "Key saved" : "Could not save the key");
        go(VM_KEY);
    } else if (lv_event_get_target(e) == g_kb) {
        ui_show_toast("Replaces the key you have: tap OK above");
    }
    mbedtls_platform_zeroize(key, sizeof(key));
    mbedtls_platform_zeroize(old, sizeof(old));
}

/* ---- all settings in a file ---- */
static bool card_free(void) {
    if (!rlp_storage_sd_available()) ui_show_toast("No SD card");
    else if (rlp_vault_locked()) ui_show_toast("Open the vault first");
    else if (rlp_update_claim_op(RLP_FLASH_OP_SD_CARD)) return true;
    else ui_show_toast("Wait for current job");
    return false;
}

/* With the vault on, one code opens all files. Without it, each backup gets a new one. */
void ui_vault_backup(lv_event_t *e) {
    if (!ui_at_board()) return;
    if (rlp_sf_there() && !ui_confirm_tap(e, ui_pal().accent, ui_pal().accent_fg, "Tap again", "Replaces the backup on the card")) return;
    if (!card_free()) return;
    uint8_t key[RLP_CF_KEY_LEN];
    esp_err_t err = rlp_vault_on() ? rlp_vault_file_key(key, true) : rlp_vault_random(key, sizeof(key));
    if (err == ESP_OK) err = rlp_sf_save(key);
    rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
    if (err == ESP_OK) {
        memcpy(s_sf_key, key, sizeof(key));
        go(VM_SF_CODE);
    } else {
        ui_show_toast(err == ESP_ERR_NO_MEM ? "Not enough memory. Try again" : "Backup failed");
    }
    mbedtls_platform_zeroize(key, sizeof(key));
}

static void sf_restore(const uint8_t key[RLP_CF_KEY_LEN]) {
    if (!rlp_update_claim_op(RLP_FLASH_OP_SWITCH)) {
        ui_show_toast("Wait for current job");
        return;
    }
    rlp_web_stop();
    rlp_net_stop();
    rlp_app_ui_show_wiping("Restoring all settings. Do not unplug power.");
    if (rlp_sf_restore(key) == ESP_OK) rlp_sys_safe_restart("settings restored");
    rlp_app_ui_show_wipe_error("The settings were not restored. The old ones are kept.");
    rlp_update_release_op(RLP_FLASH_OP_SWITCH);
}

static const char *sf_problem(esp_err_t err) {
    return err == ESP_ERR_NO_MEM            ? "Not enough memory. Try again"
           : err == ESP_ERR_INVALID_VERSION ? "From a newer OverSeer: update first"
           : err == ESP_ERR_INVALID_STATE   ? "This code is for another backup"
                                            : "The backup is damaged";
}

void ui_vault_restore(lv_event_t *e) {
    if (!ui_at_board()) return;
    if (rlp_storage_sd_available() && !rlp_sf_there()) {
        ui_show_toast("No backup on the card");
        return;
    }
    if (!card_free()) return;
    uint8_t key[RLP_CF_KEY_LEN];
    esp_err_t err = rlp_vault_on() ? rlp_vault_file_key(key, false) : ESP_ERR_NOT_FOUND;
    err = err == ESP_OK ? rlp_sf_check(key) : ESP_ERR_INVALID_STATE;
    rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
    if (err == ESP_ERR_INVALID_STATE) go(VM_SF_IN);
    else if (err != ESP_OK) ui_show_toast(sf_problem(err));
    else if (ui_confirm_tap(e, ui_pal().surface, ui_pal().text, "Tap again", "Replaces all settings and the vault")) sf_restore(key);
    mbedtls_platform_zeroize(key, sizeof(key));
}

static void sf_take_code(lv_event_t *e, const char *t) {
    uint8_t key[RLP_CF_KEY_LEN];
    if (!rlp_cf_code_read(t, key)) {
        ui_show_toast("Wrong code: check each sign");
        return;
    }
    const esp_err_t err = rlp_sf_check(key);
    if (err != ESP_OK) ui_show_toast(sf_problem(err));
    else if (lv_event_get_target(e) == g_kb) ui_show_toast("Code is right: tap OK above");
    else if (ui_confirm_tap(e, ui_pal().accent, ui_pal().accent_fg, "Sure?", "Replaces all settings and the vault")) {
        forget_typed();
        sf_restore(key);
    }
    mbedtls_platform_zeroize(key, sizeof(key));
}

static void on_sf_done(lv_event_t *e) {
    (void)e;
    forget_typed();
    ui_open_view(RLP_VIEW_CFG_BACKUP);
}

static void on_ok(lv_event_t *e) {
    if (!ui_at_board() || rlp_vault_job_busy()) return;
    const char *t = typed();
    if (s_vm == VM_KEY_IN) {
        take_key(e, t);
        return;
    }
    if (s_vm == VM_SF_IN) {
        sf_take_code(e, t);
        return;
    }
    if (s_vm == VM_NEW && !rlp_vault_pass_ok(t)) {
        ui_show_toast("Too weak: 16+ characters, real words");
        return;
    }
    if ((s_vm == VM_MENU || s_vm == VM_OLD || s_vm == VM_OFF) && rlp_vault_wait_s() > 0U) {
        ui_show_toast("Wait first");
        return;
    }
    switch (s_vm) {
        case VM_MENU:
            start(RLP_VJOB_UNLOCK, t, NULL);
            break;
        case VM_OLD:
            memcpy(s_old, t, sizeof(s_old));
            on_words(NULL);
            break;
        case VM_NEW:
            memcpy(s_first, t, sizeof(s_first));
            s_words = false;
            go(VM_REPEAT);
            break;
        case VM_REPEAT:
            if (strcmp(t, s_first) != 0) {
                if (s_words) {
                    ui_show_toast("Not the same. Look again");
                    go(VM_SUGGEST);
                    break;
                }
                mbedtls_platform_zeroize(s_first, sizeof(s_first));
                ui_show_toast("Not the same. Start again");
                go(VM_NEW);
                break;
            }
            if (s_change) start(RLP_VJOB_CHANGE, s_old, s_first);
            else start(RLP_VJOB_ON, s_first, NULL);
            break;
        case VM_OFF:
            start(RLP_VJOB_OFF, t, NULL);
            break;
        default:
            break;
    }
}

static void on_skip(lv_event_t *e) {
    (void)e;
    s_skipped = true;
    ui_show_toast("Offline: Wi-Fi stays off");
    ui_open_view(ui_home_view());
}

bool ui_vault_handle_back(void) {
    if (rlp_vault_job_busy() || s_vm == VM_DONE) return true;
    if (rlp_vault_locked()) {
        on_skip(NULL);
        return true;
    }
    if (s_vm == VM_MENU) return false;
    if (s_vm == VM_SF_CODE || s_vm == VM_SF_IN) {
        on_sf_done(NULL);
        return true;
    }
    forget_typed();
    go(VM_MENU);
    return true;
}

static void on_show(lv_event_t *e) {
    s_show = !s_show;
    if (g_ta_a) lv_textarea_set_password_mode(g_ta_a, !s_show);
    lv_obj_t *l = lv_obj_get_child(lv_event_get_target(e), 0);
    if (l) lv_label_set_text(l, s_show ? "Hide" : "Show");
}

static void on_kb_hide(lv_event_t *e) {
    (void)e; /* The keyboard stays: there is nothing below it */
}

static void on_turn_on(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    s_change = false;
    if (rlp_vault_card_backups() > 0U) go(VM_CARD_FIRST);
    else on_words(NULL);
}
static void on_change(lv_event_t *e) { (void)e; s_change = true; go(VM_OLD); }
/* NOT_FOUND: no file was ever encrypted with this vault. */
static void on_off(lv_event_t *e) {
    (void)e;
    uint8_t key[RLP_CF_KEY_LEN];
    const bool none = rlp_vault_file_key(key, false) == ESP_ERR_NOT_FOUND;
    mbedtls_platform_zeroize(key, sizeof(key));
    go(none ? VM_OFF : VM_KEY_LAST);
}
static void on_key_done(lv_event_t *e) { (void)e; go(s_vm == VM_KEY_LAST ? VM_OFF : VM_MENU); }
static void on_key_other(lv_event_t *e) { (void)e; go(VM_KEY_IN); }
static void on_key(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    uint8_t key[RLP_CF_KEY_LEN];
    const esp_err_t err = rlp_vault_file_key(key, true);
    mbedtls_platform_zeroize(key, sizeof(key));
    if (err != ESP_OK && err != ESP_ERR_INVALID_CRC) ui_show_toast("Could not make a key");
    else go(VM_KEY);
}
void ui_vault_file_key(void) { on_key(NULL); }
static void on_card(lv_event_t *e) {
    (void)e;
    if (rlp_vault_card_backups() == 0U) ui_show_toast("None on the card");
    else go(VM_CARD);
}
static void on_card_keep(lv_event_t *e) {
    if (s_vm == VM_CARD_FIRST) on_words(e);
    else go(VM_MENU);
}
static void on_card_delete(lv_event_t *e) {
    if (!ui_at_board()) return;
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again", "Saved app settings are lost")) return;
    if (!rlp_update_claim_op(RLP_FLASH_OP_SD_CARD)) {
        ui_show_toast("Wait for current job");
        return;
    }
    const uint32_t left = rlp_vault_card_delete();
    rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
    ui_show_toast(left ? "Some could not be deleted" : "Deleted");
    on_card_keep(NULL);
}
/* The secrets are only in RAM while the vault is open, and a restart cleans it. */
static void lock_now(void) {
    if (rlp_update_claim_op(RLP_FLASH_OP_SWITCH)) rlp_sys_safe_restart("vault locked");
    ui_show_toast("Wait for current job");
}
static void on_lock(lv_event_t *e) {
    if (ui_confirm_tap(e, ui_pal().accent, ui_pal().accent_fg, "Tap again", "Locks it with a restart")) lock_now();
}
static void on_idle(lv_event_t *e) {
    (void)e;
    if (!ui_at_board()) return;
    const uint32_t m = rlp_pref_get(RLP_PREF_VAULT_IDLE);
    rlp_pref_set(RLP_PREF_VAULT_IDLE, m == 0U ? 10U : m == 10U ? 30U : m == 30U ? 60U : 0U);
    ui_open_view(RLP_VIEW_VAULT);
}

void ui_vault_old_launcher(bool rollback) {
    s_rollback = rollback;
    go(VM_OLDER);
}
static void on_older_off(lv_event_t *e) { (void)e; go(rlp_vault_locked() ? VM_MENU : VM_OFF); }
static void on_older_go(lv_event_t *e) {
    if (!ui_at_board()) return;
    if (!ui_confirm_tap(e, UI_DANGER_BG, UI_DANGER_FG, "Tap again", "New passwords are plaintext")) return;
    rlp_vault_allow_old(true);
    if ((s_rollback ? rlp_update_rollback_and_reboot() : rlp_launcher_bkp_start_restore_latest()) != ESP_OK) {
        rlp_vault_allow_old(false);
        ui_show_toast("Could not start it");
    } else if (!s_rollback) {
        ui_open_view(RLP_VIEW_INSTALL);
    }
}
static void on_restart(lv_event_t *e) { (void)e; rlp_sys_safe_restart("vault"); }

static void info(lv_obj_t *body, lv_coord_t cw, const char *txt) {
    lv_obj_t *l = ui_label(body, 0, 6, cw, &lv_font_montserrat_12, ui_pal().text, txt);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
}

/* What stands next to the passphrase. */
static void hint(void) {
    if (!g_dyn_lbl) return;
    char t[96];
    const uint32_t wait = s_vm == VM_NEW || s_vm == VM_REPEAT || s_vm == VM_KEY_IN || s_vm == VM_SF_IN ? 0U : rlp_vault_wait_s();
    if (wait > 0U) snprintf(t, sizeof(t), "Too many tries. Wait %lu s", (unsigned long)wait);
    else if (s_vm == VM_MENU && g_autostart_active) {
        snprintf(t, sizeof(t), "%.24s starts in %u s. Touch to stop", g_ui_app_name, (unsigned)g_autostart_left);
    } else {
        snprintf(t, sizeof(t), "%s",
                 s_vm == VM_NEW    ? "5+ random words, not the lock code. Nobody can recover it!"
                 : s_vm == VM_REPEAT ? (s_words ? "Enter the words you wrote down" : "Enter it again")
                 : s_vm == VM_KEY_IN || s_vm == VM_SF_IN ? "The code on your paper, 28 signs"
                 : s_vm == VM_OLD  ? "The passphrase you use now"
                 : s_vm == VM_OFF  ? "Warning: then anyone with USB and any app can read them"
                                   : "Without it: no Wi-Fi, no web page");
    }
    ui_set_san(g_dyn_lbl, t);
}

static void render_input(const char *title, bool skip) {
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame(title, RLP_VIEW_VAULT, !skip, &cw, &ch);
    g_ta_a = ui_input(body, 0, 2, cw - 60, 36, s_vm == VM_KEY_IN || s_vm == VM_SF_IN ? "Code" : "Passphrase", "", true);
    lv_textarea_set_password_mode(g_ta_a, !s_show);
    lv_textarea_set_max_length(g_ta_a, RLP_VAULT_PASS_MAX);
    ui_btn_surface(body, cw - 54, 2, 54, 36, s_show ? "Hide" : "Show", on_show, NULL);
    const lv_coord_t bw = 58;
    /* Upright there is room below the buttons, otherwise it stands beside them. */
    const bool tall = ui_is_tall();
    const lv_coord_t lw = tall ? cw : cw - bw - UI_GAP - (skip ? bw + UI_GAP : 0);
    g_dyn_lbl = ui_label(body, 0, tall ? 82 : 43, lw, &lv_font_montserrat_12, ui_pal().muted, "");
    lv_label_set_long_mode(g_dyn_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_height(g_dyn_lbl, 2 * lv_font_get_line_height(&lv_font_montserrat_12));
    hint();
    if (skip) ui_btn_surface(body, cw - 2 * bw - UI_GAP, 42, bw, 34, "Skip", on_skip, NULL);
    ui_btn_accent(body, cw - bw, 42, bw, 34, "OK", on_ok, NULL);
    g_kb = ui_attach_kb(false, on_ok, on_kb_hide);
    lv_keyboard_set_textarea(g_kb, g_ta_a);
}

static void render_words(void) {
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("New passphrase", RLP_VIEW_VAULT, true, &cw, &ch);
    info(body, cw, "Write these words down on paper. Nobody can recover them.");
    lv_obj_t *l = ui_label(body, 0, 48, cw, &lv_font_montserrat_20, ui_pal().accent, s_first);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    const lv_coord_t bh = ui_btn_h(), bw = (cw - 2 * UI_GAP) / 3, y = ch - bh - 4;
    ui_btn_surface(body, 0, y, bw, bh, "My own", on_words_own, NULL);
    ui_btn_surface(body, bw + UI_GAP, y, bw, bh, "Others", on_words, NULL);
    ui_btn_accent(body, 2 * (bw + UI_GAP), y, bw, bh, "Use", on_words_use, NULL);
}

static void render_key(void) {
    lv_coord_t cw, ch;
    const bool last = s_vm == VM_KEY_LAST;
    lv_obj_t *body = ui_frame("Key for files", RLP_VIEW_VAULT, true, &cw, &ch);
    uint8_t key[RLP_CF_KEY_LEN];
    char code[RLP_CF_CODE_LEN] = "Damaged. Enter the code again";
    if (rlp_vault_file_key(key, false) == ESP_OK) rlp_cf_code(key, code);
    mbedtls_platform_zeroize(key, sizeof(key));
    info(body, cw, last ? "Write this code down. Without the vault only this code opens your .enc files."
                        : "Write this code down. It opens your .enc files on a PC, on another board, or after a reset.");
    lv_obj_t *l = ui_label(body, 0, ui_is_tall() ? 66 : 50, cw, &lv_font_montserrat_20, ui_pal().accent, code);
    mbedtls_platform_zeroize(code, sizeof(code));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    const lv_coord_t bh = ui_btn_h(), bw = (cw - UI_GAP) / 2;
    if (!last) ui_btn_surface(body, 0, ch - bh - 4, bw, bh, "Enter a code", on_key_other, NULL);
    ui_btn_accent(body, last ? 0 : bw + UI_GAP, ch - bh - 4, last ? cw : bw, bh, last ? "Written down" : "Done", on_key_done, NULL);
}

static void render_sf_code(void) {
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Backup saved", RLP_VIEW_VAULT, true, &cw, &ch);
    char code[RLP_CF_CODE_LEN];
    rlp_cf_code(s_sf_key, code);
    info(body, cw, rlp_vault_on() ? "Only this code opens the backup. It is the same as for your .enc files. Write it down."
                                  : "Only this code opens the backup. Write it down now: it is not shown again.");
    lv_obj_t *l = ui_label(body, 0, ui_is_tall() ? 66 : 50, cw, &lv_font_montserrat_20, ui_pal().accent, code);
    mbedtls_platform_zeroize(code, sizeof(code));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    const lv_coord_t bh = ui_btn_h();
    ui_btn_accent(body, 0, ch - bh - 4, cw, bh, "Written down", on_sf_done, NULL);
}

static void render_older(void) {
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Older launcher", RLP_VIEW_VAULT, true, &cw, &ch);
    info(body, cw, "This version does not know the vault. It cannot open your saved passwords, and saves new ones "
                   "unencrypted.\n\nBetter turn the vault off first. Then start this again.");
    const lv_coord_t bh = ui_btn_h(), bw = (cw - UI_GAP) / 2;
    ui_btn_danger(body, 0, ch - bh - 4, bw, bh, "Go on", on_older_go, NULL);
    ui_btn_accent(body, bw + UI_GAP, ch - bh - 4, bw, bh, "Turn off", on_older_off, NULL);
}

static void render_card(void) {
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Card backups", RLP_VIEW_VAULT, true, &cw, &ch);
    char t[256];
    snprintf(t, sizeof(t), "The SD card has %lu saved app settings. They are not encrypted and may hold Wi-Fi "
             "passwords. New ones are encrypted while the vault is on.\n\nDelete them? The apps lose these backups.",
             (unsigned long)rlp_vault_card_backups());
    info(body, cw, t);
    const lv_coord_t bh = ui_btn_h(), bw = (cw - UI_GAP) / 2;
    ui_btn_surface(body, 0, ch - bh - 4, bw, bh, "Keep", on_card_keep, NULL);
    ui_btn_danger(body, bw + UI_GAP, ch - bh - 4, bw, bh, "Delete", on_card_delete, NULL);
}

void ui_render_vault(void) {
    lv_coord_t cw, ch;
    const lv_coord_t bh = ui_btn_h();
    if (rlp_vault_job_busy()) {
        lv_obj_t *body = ui_frame("Secrets vault", RLP_VIEW_VAULT, false, &cw, &ch);
        info(body, cw, "Working...\n\nDo not unplug power.");
        return;
    }
    if (s_vm == VM_OLDER) {
        render_older();
        return;
    }
    if (rlp_vault_locked()) {
        s_vm = VM_MENU;
        render_input("Passphrase", true);
        return;
    }
    switch (s_vm) {
        case VM_SUGGEST: render_words(); return;
        case VM_NEW:    render_input("New passphrase", false); return;
        case VM_REPEAT: render_input("Repeat", false); return;
        case VM_OLD:    render_input("Old passphrase", false); return;
        case VM_OFF:    render_input("Turn vault off", false); return;
        case VM_KEY:
        case VM_KEY_LAST: render_key(); return;
        case VM_KEY_IN: render_input("Enter a code", false); return;
        case VM_SF_CODE: render_sf_code(); return;
        case VM_SF_IN:  render_input("Backup code", false); return;
        case VM_CARD:
        case VM_CARD_FIRST: render_card(); return;
        case VM_DONE: {
            lv_obj_t *body = ui_frame("Vault is on", RLP_VIEW_VAULT, false, &cw, &ch);
            snprintf(g_ui_fmt, sizeof(g_ui_fmt), "The installed app or its data holds %lu copies of your secrets. "
                     "They stay there and are not encrypted. Remove the app or clear its data to erase them.",
                     (unsigned long)s_copies);
            char t[256];
            snprintf(t, sizeof(t), "%.255s", g_ui_fmt);
            info(body, cw, t);
            ui_btn_accent(body, 0, ch - bh - 4, cw, bh, "Restart", on_restart, NULL);
            return;
        }
        default: break;
    }
    lv_obj_t *body = ui_frame("Secrets vault", RLP_VIEW_ADVANCED, true, &cw, &ch);
    if (!rlp_vault_on()) {
        info(body, cw, "Encrypts saved Wi-Fi, hotspot, web PIN, GitHub token and keys with a passphrase.\n"
                       "You enter it after each start. Without it Wi-Fi and the web page stay off.\n"
                       "A forgotten passphrase cannot be recovered: only wiping the board helps.\n"
                       "Not encrypted: apps, their data, and files on the card that you do not encrypt.");
        ui_btn_accent(body, 0, ch - bh - 4, cw, bh, "Turn on", on_turn_on, NULL);
        return;
    }
    const lv_coord_t rh = ui_is_big() ? 52 : 40, hw = (cw - UI_GAP) / 2;
    const uint32_t idle = rlp_pref_get(RLP_PREF_VAULT_IDLE);
    char n[24];
    snprintf(n, sizeof(n), "%lu", (unsigned long)rlp_vault_card_backups());
    ui_value_row(body, 0, 4 + rh + UI_GAP, cw, rh, "Change passphrase", "", on_change, NULL);
    ui_value_row(body, 0, 4 + 2 * (rh + UI_GAP), hw, rh, "Old copies", n, on_card, NULL);
    ui_btn_surface(body, hw + UI_GAP, 4 + 2 * (rh + UI_GAP), hw, rh, "Key for files", on_key, NULL);
    ui_value_row(body, 0, 4 + 3 * (rh + UI_GAP), cw, rh, "Turn vault off", "On", on_off, NULL);
    ui_btn_accent(body, 0, 4, hw, rh, "Lock now", on_lock, NULL);
    if (idle > 0U) snprintf(n, sizeof(n), "Auto: %lu min", (unsigned long)idle);
    else snprintf(n, sizeof(n), "Auto: Off");
    ui_btn_surface(body, hw + UI_GAP, 4, hw, rh, n, on_idle, NULL);
}

static void finished(const rlp_vault_result_t *r) {
    char wait[40];
    const char *msg = NULL;
    s_vm = VM_MENU;
    if (r->err == ESP_OK) {
        switch (r->job) {
            case RLP_VJOB_UNLOCK:
                rlp_cfg_vault_opened();
                rlp_web_vault_opened();
                rlp_destruct_check_in_known(); /* Only the owner knows the passphrase */
                if (rlp_sys_get_state() == RLP_SYS_RUNNING) rlp_net_start_services();
                if (g_view == RLP_VIEW_VAULT) ui_open_view(ui_home_view());
                ui_show_toast("Vault is open");
                return;
            case RLP_VJOB_ON:
                s_copies = r->copies;
                if (r->copies > 0U) {
                    go(VM_DONE);
                    return;
                }
                rlp_sys_safe_restart("vault"); /* Erases the plaintext */
                return;
            case RLP_VJOB_CHANGE:
                rlp_sys_safe_restart("vault"); /* Erases the old copy of the key */
                return;
            default:
                msg = "Vault is off";
                break;
        }
    } else if (rlp_vault_wait_s() > 0U) {
        snprintf(wait, sizeof(wait), "Wrong. Wait %lu s", (unsigned long)rlp_vault_wait_s());
        msg = wait;
    } else {
        msg = r->err == ESP_ERR_INVALID_CRC || r->err == ESP_ERR_INVALID_ARG ? "Wrong passphrase"
              : r->err == ESP_ERR_NOT_FINISHED ? "Wait for current job"
              : r->err == ESP_ERR_NO_MEM       ? "Not enough memory. Try again"
                                               : "Failed. Nothing was changed";
    }
    ui_show_toast(msg);
    if (g_view == RLP_VIEW_VAULT) ui_open_view(RLP_VIEW_VAULT);
}

/* Touches and mouse clicks on the live screen count as use, and so do changes on the web page. */
static void auto_lock(bool busy) {
    static uint32_t s_busy_at;
    const uint32_t now = lv_tick_get(), limit = rlp_pref_get(RLP_PREF_VAULT_IDLE) * 60000U;
    if (busy || !rlp_vault_on() || rlp_vault_locked()) s_busy_at = now;
    else if (limit > 0U && now - s_busy_at > limit && lv_disp_get_inactive_time(NULL) > limit && rlp_web_idle_ms() > limit) {
        s_busy_at = now; /* If a job is running after all: later */
        lock_now();
    }
}

void ui_vault_tick(bool busy) {
    auto_lock(busy);
    rlp_vault_result_t r;
    if (rlp_vault_job_take(&r)) finished(&r);
    else if (g_view == RLP_VIEW_VAULT && !rlp_vault_job_busy()) hint();
}
