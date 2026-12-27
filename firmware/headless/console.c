/*
 * The console on the USB port, 115200 baud. For people, and for the web installer (site/setup.js):
 *   @key value   something the board tells
 *   @ask what    the next line is the answer, and it is not shown while typed
 *   @ok, @no     the end of a command
 * Lines without @ belong to the log.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_manager/app_install.h"
#include "app_manager/app_prefs.h"
#include "board.h"
#include "configuration_manager/configuration_manager.h"
#include "console_logic.h"
#include "diagnostics_manager/diagnostics_manager.h"
#include "driver/uart.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "github_manager/github_manager.h"
#include "headless.h"
#include "logging_manager/logging_manager.h"
#include "network_manager/network_manager.h"
#include "network_manager/relay.h"
#include "network_manager/vpn.h"
#include "network_manager/vpn_logic.h"
#include "mbedtls/platform_util.h"
#include "rlp_version.h"
#include "storage_manager/storage_manager.h"
#include "storage_manager/usb_files.h"
#include "system_manager/destruct.h"
#include "system_manager/system_manager.h"
#include "update_manager/crypto_verify.h"
#include "update_manager/update_manager.h"
#include "vault/vault_board.h"
#include "web_ui/web_server.h"
#include "web_ui/web_tls.h"
#if RLP_IS_S3
#include "hal/usb_serial_jtag_ll.h"
#endif

typedef enum { ASK_NOTHING = 0, ASK_WIFI, ASK_PIN, ASK_CODE, ASK_PASSPHRASE, ASK_ERASE, ASK_SETTINGS, ASK_VPN } ask_t;

static rlp_con_line_t s_line;
static ask_t s_ask;
static char  s_ssid[33];
static char *s_conf; /* Text of the tunnel file while it comes in */
static bool  s_scan, s_join;
static int64_t s_join_until;

static void __attribute__((format(printf, 1, 2))) say(const char *fmt, ...) {
    char b[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    printf("%s\n", b); /* In one piece: other tasks write their log here too */
}

static void answer(bool ok, const char *msg) { say("@%s %s", ok ? "ok" : "no", msg ? msg : ""); }
static void answer_err(esp_err_t err, const char *bad) { answer(err == ESP_OK, err == ESP_OK ? "" : bad); }

static void ask(ask_t what, const char *text) {
    s_ask = what;
    say("@ask %s", text);
}

void rlp_console_init(void) {
    uart_driver_install(UART_NUM_0, 512, 0, 0, NULL, 0);
    rlp_con_clear(&s_line);
}

/* Only the lock code opens a locked board, here as on a screen. */
static bool locked(void) {
    rlp_destruct_status_t d;
    rlp_destruct_get(&d);
    return d.locked;
}

/* ---- Commands ---- */

static void cmd_status(char *arg) {
    (void)arg;
    rlp_net_status_t ns;
    rlp_net_get_status(&ns);
    say("@board %s", g_board.id);
    say("@version %s (%s)", RLP_FW_VERSION, rlp_build_commit());
    say("@state %s", rlp_sys_state_str(rlp_sys_get_state()));
    if (locked()) {
        say("@locked yes");
        return answer(true, NULL);
    }
    char t[40];
    rlp_con_plain(t, sizeof(t), ns.ssid);
    if (ns.connected) {
        say("@wifi %s", t);
        say("@ip %s", ns.ip);
        say("@url https://%s/", ns.ip);
    } else {
        say("@wifi -");
    }
    char name[33], pass[RLP_AP_PASS_MAX + 1], ip[16];
    if (rlp_net_hotspot_info(name, pass, ip)) {
        rlp_con_plain(t, sizeof(t), name);
        say("@hotspot %s", t);
        say("@hotspot_url https://%s/", ip);
    } else {
        say("@hotspot -");
    }
    char fp[RLP_TLS_FP_FULL_STR_LEN];
    if (rlp_web_tls_get_fp_full(fp)) say("@cert %s", fp);
    say("@web %s", rlp_cfg_get()->web_ui_enabled == 0U ? "off" : rlp_web_is_running() ? "on" : "waiting for a network");
    const rlp_storage_info_t *st = rlp_storage_get_info();
    if (st->sd_ok) say("@card %lu MB, %lu MB free", (unsigned long)st->sd_total_mb, (unsigned long)st->sd_free_mb);
    else say("@card %s", RLP_SD_PIN_CS < 0 ? "off" : "not found");
    char app[RLP_INST_NAME_MAX + 1U];
    if (rlp_inst_app_name(app, sizeof(app))) {
        rlp_con_plain(app, sizeof(app), app);
        say("@app %s", app);
    }
    say("@unsigned %s", rlp_sec_get_allow_unsigned_apps() ? "on" : "off");
    if (rlp_vault_on()) say("@vault %s", rlp_vault_locked() ? "locked" : "open");
    if (st->nvs_damaged) say("@settings damaged");
    say("@memory %lu", (unsigned long)esp_get_free_heap_size());
    answer(true, NULL);
}

static void cmd_scan(char *arg) {
    (void)arg;
    if (rlp_net_start_scan() != ESP_OK) return answer(false, "Wi-Fi is off or busy");
    s_scan = true; /* The answer follows from the poll */
}

static void end_scan(void) {
    s_scan = false;
    rlp_wifi_ap_t *ap = calloc(RLP_MAX_WIFI_SCAN, sizeof(*ap));
    const size_t n = ap ? rlp_net_get_scan_results(ap, RLP_MAX_WIFI_SCAN) : 0;
    for (size_t i = 0; i < n; ++i) {
        char t[33];
        rlp_con_plain(t, sizeof(t), ap[i].ssid);
        if (t[0] != '\0') say("@net %d %s %s", (int)ap[i].rssi, ap[i].open ? "open" : "lock", t);
    }
    free(ap);
    answer(true, n > 0U ? NULL : "No network found");
}

static void cmd_join(char *arg) {
    if (rlp_sys_get_state() != RLP_SYS_RUNNING) return answer(false, "Not in this state. Type: restart");
    if (!rlp_vault_net_ok()) return answer(false, "The vault is locked. Type: vault");
    if (arg[0] == '\0' || strlen(arg) >= sizeof(s_ssid)) return answer(false, "join NAME, at most 32 characters");
    snprintf(s_ssid, sizeof(s_ssid), "%s", arg);
    ask(ASK_WIFI, "Wi-Fi password, empty for an open network");
}

static void do_join(const char *pass) {
    const size_t n = strlen(pass);
    if (n != 0U && (n < 8U || n > 63U)) return answer(false, "The password has 8 to 63 characters");
    rlp_net_connect(s_ssid, pass, true);
    s_join = true;
    s_join_until = esp_timer_get_time() + 25000000LL;
}

static void end_join(void) {
    rlp_net_status_t ns;
    rlp_net_get_status(&ns);
    if (ns.connected && strcmp(ns.ssid, s_ssid) == 0 && ns.ip[0] != '\0') {
        s_join = false;
        say("@ip %s", ns.ip);
        say("@url https://%s/", ns.ip);
        answer(true, "Connected. Type pin for the PIN of the web page");
    } else if (esp_timer_get_time() > s_join_until) {
        s_join = false;
        answer(false, ns.last_error[0] ? ns.last_error : "No connection. Check name and password. The board needs 2.4 GHz");
    }
}

static void drop_conf(void) {
    if (s_conf) memset(s_conf, 0, RLP_VPN_CONF_MAX + 1U);
    free(s_conf);
    s_conf = NULL;
}

static void cmd_vpn(char *arg) {
    if (rlp_vault_locked()) return answer(false, "The vault is locked. Type: vault");
    if (strcmp(arg, "set") == 0) {
        drop_conf();
        s_conf = calloc(1, RLP_VPN_CONF_MAX + 1U);
        if (!s_conf) return answer(false, "Not enough memory");
        return ask(ASK_VPN, "Paste the WireGuard .conf file. Then a line with only: end");
    }
    if (strcmp(arg, "on") == 0 || strcmp(arg, "off") == 0) {
        return answer_err(rlp_vpn_enable(arg[1] == 'n'), "Not set up. Type: vpn set");
    }
    if (strcmp(arg, "forget") == 0) return answer_err(rlp_vpn_forget(), "Not saved");
    rlp_vpn_status_t v;
    rlp_vpn_get(&v);
    say("@vpn %s", rlp_vpn_state_text(v.state));
    if (v.state != RLP_VPN_NONE) {
        say("@vpn_url https://%s/", v.ip);
        say("@vpn_peer %s", v.host);
    }
    answer(true, NULL);
}

static void cmd_relay(char *arg) {
    if (rlp_vault_locked()) return answer(false, "The vault is locked. Type: vault");
    if (strcmp(arg, "on") == 0 || strcmp(arg, "off") == 0) {
        return answer_err(rlp_relay_enable(arg[1] == 'n'), "Not set up. Type: relay ADDRESS");
    }
    if (strcmp(arg, "forget") == 0) return answer_err(rlp_relay_forget(), "Not saved");
    if (arg[0]) {
        const char *bad = rlp_relay_set(arg);
        if (bad) return answer(false, bad);
    }
    say("@relay %s", rlp_relay_state_text(rlp_relay_state()));
    char link[RLP_RELAY_LINK_MAX];
    if (rlp_relay_link(link, NULL)) say("@relay_link %s", link);
    mbedtls_platform_zeroize(link, sizeof(link));
    answer(true, NULL);
}

/* True: more lines follow. */
static bool take_conf(const char *t) {
    if (strcmp(t, "end") != 0) {
        const size_t have = strlen(s_conf), n = strlen(t);
        if (have + n + 1U <= RLP_VPN_CONF_MAX) {
            memcpy(s_conf + have, t, n);
            s_conf[have + n] = '\n';
            return true;
        }
        drop_conf();
        answer(false, "This file is too long");
        return false;
    }
    const char *bad = rlp_vpn_set_conf(s_conf);
    drop_conf();
    answer(!bad, bad ? bad : "Saved. Type vpn to see the state");
    return false;
}

static void cmd_pin(char *arg) {
    if (rlp_vault_locked()) return answer(false, "The vault is locked. Type: vault");
    if (strcmp(arg, "set") == 0) return ask(ASK_PIN, "New PIN, 6 to 12 digits");
    if (strcmp(arg, "random") == 0) {
        rlp_sec_clear_web_pin();
        rlp_web_reload_pin();
    }
    say("@pin %s", rlp_web_get_admin_pin());
    answer(true, rlp_web_is_custom_pin() ? NULL : "This PIN changes at every start. Type: pin set");
}

static void cmd_hotspot(char *arg) {
    if (strcmp(arg, "on") == 0 || strcmp(arg, "off") == 0) {
        rlp_pref_set(RLP_PREF_HOTSPOT, arg[1] == 'n' ? 1U : 0U);
    } else if (arg[0] != '\0') {
        return answer(false, "hotspot on, or hotspot off");
    }
    if (rlp_vault_locked()) return answer(false, "The vault is locked. Type: vault");
    rlp_ap_cfg_t *ap = calloc(1, sizeof(*ap));
    if (!ap) return answer(false, "Low memory");
    rlp_net_hotspot_cfg(ap);
    char t[33];
    rlp_con_plain(t, sizeof(t), ap->name);
    say("@hotspot %s", rlp_pref_get(RLP_PREF_HOTSPOT) ? "on" : "off");
    say("@hotspot_name %s", t);
    say("@hotspot_password %s", ap->pass);
    memset(ap, 0, sizeof(*ap));
    free(ap);
    answer(true, NULL);
}

static void cmd_web(char *arg) {
    const bool on = strcmp(arg, "on") == 0;
    if (!on && strcmp(arg, "off") != 0) return answer(false, "web on, or web off");
    rlp_cfg_get()->web_ui_enabled = on ? 1 : 0;
    answer_err(rlp_cfg_save(), "Not saved");
}

static void cmd_unsigned(char *arg) {
    const bool on = strcmp(arg, "on") == 0;
    if (!on && strcmp(arg, "off") != 0) return answer(false, "unsigned on, or unsigned off");
    answer_err(rlp_sec_set_allow_unsigned_apps(on), "Not saved");
}

static void cmd_key(char *arg) {
    if (strcmp(arg, "yes") == 0) return answer_err(rlp_crypto_approve_pending_pubkey(), "No key is waiting");
    if (strcmp(arg, "no") == 0) return answer_err(rlp_crypto_reject_pending_pubkey(), "No key is waiting");
    rlp_key_info_t k;
    rlp_crypto_get_key_info(&k);
    say("@key %s", k.provisioned ? k.fingerprint : "-");
    if (!k.pending_approval) return answer(true, "Send a key with the web page: Settings");
    say("@key_new %s", k.pending_fp);
    answer(true, "If you know this new key: key yes. If not: key no");
}

static void cmd_update(char *arg) {
    rlp_gh_status_t *g = calloc(1, sizeof(*g));
    rlp_gh_release_t *rel = calloc(1, sizeof(*rel));
    if (!g || !rel) {
        answer(false, "Low memory");
    } else if (strcmp(arg, "install") == 0) {
        if (!rlp_gh_get_pending_release(rel)) answer(false, "Type update first, then wait for a new version");
        else answer_err(rlp_gh_start_download_install(rel, true), "Busy");
    } else {
        rlp_gh_get_status(g);
        say("@update %s", g->update_available ? g->available_tag : g->status_msg[0] ? g->status_msg : "-");
        if (g->update_available) {
            answer(true, rlp_crypto_has_pubkey() ? "To install it: update install"
                                                 : "To install it: update install. This board has no update key, so nobody checks who made it");
        } else {
            answer(rlp_gh_trigger_async(3), "Asking GitHub. Type update again in some seconds");
        }
    }
    free(g);
    free(rel);
}

static void cmd_card(char *arg) {
    uint32_t v = 0;
    if (strcmp(arg, "on") == 0) arg = RLP_IS_S3 ? "12 13 11 10" : "18 19 23 5";
    if (strcmp(arg, "off") != 0 && !rlp_con_parse_pins(arg, RLP_IS_S3, &v)) {
        say("@card_pins %d %d %d %d", RLP_SD_PIN_SCK, RLP_SD_PIN_MISO, RLP_SD_PIN_MOSI, RLP_SD_PIN_CS);
        return answer(false, "card on, card off, or card SCK MISO MOSI CS with four pin numbers");
    }
    if (rlp_update_get_active_op() != RLP_FLASH_OP_NONE || rlp_inst_is_busy()) return answer(false, "Wait for current job");
    if (rlp_pref_set(RLP_PREF_SD_PINS, v) != ESP_OK) return answer(false, "Not saved");
    answer(true, "The board restarts");
    rlp_sys_safe_restart("card pins");
}

static void cmd_app(char *arg) {
    if (strcmp(arg, "start") == 0) {
        say("@app_start RESET leads back"); /* If it works, the board restarts and there is no @ok */
        const char *why = rlp_headless_start_app();
        return answer(why == NULL, why);
    }
    long s;
    char *end;
    if (strncmp(arg, "auto ", 5) == 0 && (s = strtol(arg + 5, &end, 10)) >= 0 && s <= 60 && end != arg + 5 && *end == '\0') {
        return answer_err(rlp_pref_set(RLP_PREF_AUTOSTART, (uint32_t)s), "Not saved");
    }
    if (strcmp(arg, "stay") == 0 || strcmp(arg, "return") == 0) {
        rlp_destruct_status_t d;
        rlp_destruct_get(&d);
        if (arg[0] == 's' && d.lock_start) return answer(false, "Off while it locks at every start");
        return answer_err(rlp_update_set_reset_mode(arg[0] == 's' ? RLP_RESET_STAY : RLP_RESET_HOME), "Not saved");
    }
    char app[RLP_INST_NAME_MAX + 1U];
    const bool has = rlp_inst_app_name(app, sizeof(app));
    if (has) rlp_con_plain(app, sizeof(app), app);
    say("@app %s", has ? app : "-");
    say("@app_auto %lu", (unsigned long)rlp_pref_get(RLP_PREF_AUTOSTART));
    say("@app_reset %s", rlp_update_get_reset_mode() == RLP_RESET_STAY ? "stay" : "return");
    answer(true, NULL);
}

static void cmd_files(char *arg) {
    (void)arg;
    rlp_usbf_start(false);
}

static void cmd_log(char *arg) {
    (void)arg;
    rlp_log_entry_t e;
    for (size_t i = 0; rlp_log_get(i, &e); ++i) say("@log %lu %s: %s", (unsigned long)e.uptime_ms, e.tag, e.msg);
    answer(true, NULL);
}

static void cmd_unlock(char *arg) {
    (void)arg;
    if (!locked()) return answer(true, "Not locked");
    ask(ASK_CODE, "Lock code");
}

static void cmd_vault(char *arg) {
    (void)arg;
    if (!rlp_vault_on()) return answer(true, "The vault is off");
    if (!rlp_vault_locked()) return answer(true, "The vault is open");
    ask(ASK_PASSPHRASE, "Passphrase of the vault");
}

static void cmd_restart(char *arg) {
    if (strcmp(arg, "safe") == 0) {
        answer(true, "Safe mode");
        rlp_sys_request_safe_mode("console");
        return;
    }
    answer(true, NULL);
    rlp_sys_safe_restart("console");
}

static void cmd_rollback(char *arg) {
    (void)arg;
    answer_err(rlp_update_rollback_and_reboot(), "There is no other launcher");
}

static void cmd_wipe(char *arg) {
    (void)arg;
    if (rlp_storage_get_info()->nvs_damaged) return ask(ASK_SETTINGS, "The settings cannot be read. To erase all of them, type ERASE");
    ask(ASK_ERASE, "Erases all settings, the installed app and its data. The SD card stays. To do it, type ERASE");
}

static void cmd_help(char *arg);

static const struct {
    const char *name;
    void (*run)(char *arg);
    bool when_locked;
    const char *help;
} k_cmds[] = {
    { "help",     cmd_help,     true,  "this list" },
    { "status",   cmd_status,   true,  "address, networks, card, app" },
    { "scan",     cmd_scan,     false, "Wi-Fi networks nearby" },
    { "join",     cmd_join,     false, "join NAME: connect to a network. It asks for the password" },
    { "pin",      cmd_pin,      false, "PIN of the web page. pin set: choose one. pin random: a new one at every start" },
    { "hotspot",  cmd_hotspot,  false, "hotspot on/off: a network of the board's own. Holding BOOT for 3 s does the same" },
    { "web",      cmd_web,      false, "web on/off: the web page" },
    { "vpn",      cmd_vpn,      false, "access from outside with WireGuard. vpn set, vpn on/off, vpn forget" },
    { "relay",    cmd_relay,    false, "access from outside over a relay. relay ADDRESS, relay on/off, relay forget" },
    { "unsigned", cmd_unsigned, false, "unsigned on/off: allow apps without a signature" },
    { "key",      cmd_key,      false, "the update key. key yes, key no: a new key that was sent" },
    { "update",   cmd_update,   false, "looks for a new OverSeer. update install" },
    { "card",     cmd_card,     false, "SD card. card on, card off, card SCK MISO MOSI CS" },
    { "files",    cmd_files,    false, "the files on the card for the web installer" },
    { "app",      cmd_app,      false, "app start. app auto 0-60: starts after so many seconds, 0 never. app stay/return: what RESET does" },
    { "log",      cmd_log,      false, "the last messages" },
    { "vault",    cmd_vault,    false, "opens the secrets vault" },
    { "unlock",   cmd_unlock,   true,  "opens a locked board" },
    { "restart",  cmd_restart,  true,  "restart, restart safe" },
    { "rollback", cmd_rollback, false, "back to the launcher before the last update" },
    { "wipe",     cmd_wipe,     false, "erases the board. It asks first" },
};

static void cmd_help(char *arg) {
    (void)arg;
    for (size_t i = 0; i < sizeof(k_cmds) / sizeof(k_cmds[0]); ++i) say("@help %-9s %s", k_cmds[i].name, k_cmds[i].help);
    answer(true, NULL);
}

static void take_answer(char *t) {
    const ask_t what = s_ask;
    s_ask = ASK_NOTHING;
    switch (what) {
        case ASK_VPN:
            if (take_conf(t)) s_ask = ASK_VPN;
            return;
        case ASK_WIFI: return do_join(t);
        case ASK_PIN:
            if (rlp_sec_set_web_pin(t) != ESP_OK) return answer(false, "Need 6 to 12 digits");
            rlp_web_reload_pin();
            return answer(true, "PIN saved");
        case ASK_CODE:
            return answer_err(rlp_destruct_unlock(t, true), "Wrong code, or wait after too many wrong codes");
        case ASK_PASSPHRASE:
            /* The answer follows when the job has ended: main_headless.c */
            if (rlp_vault_job_start(RLP_VJOB_UNLOCK, t, NULL) != ESP_OK) answer(false, "Wait for current job");
            return;
        case ASK_ERASE:
        case ASK_SETTINGS: {
            if (strcmp(t, "ERASE") != 0) return answer(false, "Nothing was erased");
            const esp_err_t err = what == ASK_ERASE ? rlp_sys_wipe_device() : rlp_storage_erase_settings();
            answer_err(err, "Not possible now");
            if (what == ASK_SETTINGS && err == ESP_OK) rlp_sys_safe_restart("settings erased");
            return;
        }
        default: return;
    }
}

static void run_line(char *t) {
    if (s_ask != ASK_NOTHING) return take_answer(t);
    while (*t == ' ') ++t;
    if (*t == '\0') return;
    if (rlp_headless_halted() && strcmp(t, "restart") != 0) return answer(false, "Type: restart");
    char *arg = NULL;
    for (size_t i = 0; i < sizeof(k_cmds) / sizeof(k_cmds[0]); ++i) {
        if (!rlp_con_is(t, k_cmds[i].name, &arg)) continue;
        if (!k_cmds[i].when_locked && locked()) return answer(false, "The board is locked. Type: unlock");
        return k_cmds[i].run(arg);
    }
    answer(false, "Unknown. Type: help");
}

static bool take_byte(uint8_t c) {
    const rlp_con_ev_t ev = rlp_con_feed(&s_line, c);
    const bool show = s_ask == ASK_NOTHING;
    switch (ev) {
        case RLP_CON_CHAR: if (show) putchar(c); break;
        case RLP_CON_BACK: if (show) fputs("\b \b", stdout); break;
        case RLP_CON_CANCEL:
            putchar('\n');
            drop_conf();
            if (s_ask != ASK_NOTHING) answer(false, "Cancelled");
            s_ask = ASK_NOTHING;
            break;
        case RLP_CON_LONG:
            putchar('\n');
            drop_conf();
            s_ask = ASK_NOTHING;
            answer(false, "The line is too long");
            break;
        case RLP_CON_DONE:
            putchar('\n');
            run_line(s_line.text);
            rlp_con_clear(&s_line);
            return true;
        default: break;
    }
    fflush(stdout);
    return false;
}

static bool read_byte(uint8_t *c) {
    if (uart_read_bytes(UART_NUM_0, c, 1, 0) == 1) return true;
#if RLP_IS_S3 /* The USB socket of the chip itself */
    return usb_serial_jtag_ll_rxfifo_data_available() && usb_serial_jtag_ll_read_rxfifo(c, 1) == 1U;
#else
    return false;
#endif
}

bool rlp_console_poll(void) {
    if (rlp_usbf_state() != RLP_USBF_OFF) return false; /* The line is in use */
    /* While scan or join goes on, the next command waits in the buffer. */
    if (s_scan) {
        if (!rlp_net_is_scanning()) end_scan();
        return false;
    }
    if (s_join) {
        end_join();
        return false;
    }
    uint8_t c;
    while (read_byte(&c)) if (take_byte(c)) return true;
    return false;
}
