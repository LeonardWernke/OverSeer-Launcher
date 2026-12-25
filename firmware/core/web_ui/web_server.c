#include "web_ui/web_server.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <dirent.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "app_manager/app_download.h"
#include "app_manager/app_updates.h"
#include "app_manager/app_data.h"
#include "app_manager/app_prefs.h"
#include "app_manager/app_rules.h"
#include "app_manager/app_space.h"
#include "app_manager/app_wide.h"
#include "board.h"
#include "app_manager/app_install.h"
#include "app_manager/app_net.h"
#include "app_manager/sd_files.h"
#include "app_manager/sd_files_logic.h"
#include "app_ui.h"
#include "cJSON.h"
#include "configuration_manager/configuration_manager.h"
#include "diagnostics_manager/diagnostics_manager.h"
#include "diagnostics_manager/plain_code.h"
#include "display/ili9341_driver.h"
#include "esp_http_server.h"
#include "esp_https_server.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "github_manager/github_manager.h"
#include "live_view.h"
#include "hardware_manager/hardware_manager.h"
#include "logging_manager/logging_manager.h"
#include "network_manager/http_stream.h"
#include "lwip/sockets.h"
#include "network_manager/network_logic.h"
#include "network_manager/network_manager.h"
#include "network_manager/peer.h"
#include "network_manager/relay.h"
#include "network_manager/vpn.h"
#include "network_manager/vpn_logic.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "rlp_brand.h"
#include "storage_manager/launcher_backup.h"
#include "storage_manager/fast_read.h"
#include "storage_manager/storage_manager.h"
#include "system_manager/destruct.h"
#include "system_manager/system_manager.h"
#include "update_manager/crypto_verify.h"
#include "update_manager/ota_txn.h"
#include "update_manager/update_manager.h"
#include "vault/vault_board.h"
#include "web_ui/web_page.h"
#include "web_ui/web_session_logic.h"
#include "web_ui/web_tls.h"

#define RLP_MAX_SESSIONS        2
#define RLP_WEB_FS_CHUNK        4096U
#define RLP_WEB_SAVE_MAX        32768U
#define RLP_WEB_UPLOAD_MAX      (64U * 1024U * 1024U)
#define RLP_WEB_APP_MAX         (16U * 1024U * 1024U)
#define RLP_WEB_NVS_MAX_NS      32U
#define RLP_WEB_NVS_MAX_KEYS    64U

typedef struct {
    bool    active;
    char    token[33];
    char    csrf[33];
    int64_t start_us;
    int64_t expires_us;
    bool    owner;      /* The owner's code was right in this sign-in: checking in needs it only once */
} rlp_web_session_t;

/* A sign-in that goes on after the restart that it asked for. Used once. */
#define KEEP_NS  "seer_web"
#define KEEP_KEY "keep"
typedef struct {
    char token[33];
    char csrf[33];
} keep_t;

static httpd_handle_t    s_srv = NULL;
static httpd_handle_t    s_redir_srv = NULL;
/* The UI, the installer and a wipe start and stop the servers from different tasks. */
static SemaphoreHandle_t s_srv_lock = NULL;
/* The page has two doors, HTTPS and the relay. Only one request at a time: the handlers share their data. */
static SemaphoreHandle_t s_one;
static int64_t           s_srv_fail_us = 0;
static char              s_admin_pin[RLP_WEB_PIN_MAX + 1U] = "000000";
static bool              s_custom_pin = false;
static bool              s_pin_ready = false;
static rlp_web_session_t s_sessions[RLP_MAX_SESSIONS];
static rlp_pin_guard_t   s_guard;

/* The device at the other end, as one number. 0: not known. */
static uint32_t peer_of(httpd_req_t *req) {
    struct sockaddr_storage a = {0};
    socklen_t len = sizeof(a);
    if (getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&a, &len) != 0) return 0;
    if (a.ss_family == AF_INET) return ((const struct sockaddr_in *)&a)->sin_addr.s_addr;
#if CONFIG_LWIP_IPV6
    if (a.ss_family == AF_INET6) {
        uint32_t w[4];
        memcpy(w, &((const struct sockaddr_in6 *)&a)->sin6_addr, sizeof(w));
        return w[0] ^ w[1] ^ w[2] ^ w[3];
    }
#endif
    return 0;
}

/* How the visitor reaches this board. The page must not be able to cut the way it uses: from far away nobody could
 * bring it back. Such changes are made at the board, or over another way. */
typedef enum { WAY_WIFI = 0, WAY_HOTSPOT, WAY_TUNNEL, WAY_RELAY } way_in_t;

static way_in_t way_of(httpd_req_t *req) {
    struct sockaddr_storage a = {0};
    socklen_t len = sizeof(a);
    uint32_t ip = 0;
    if (getsockname(httpd_req_to_sockfd(req), (struct sockaddr *)&a, &len) != 0) return WAY_WIFI;
    if (a.ss_family == AF_INET) ip = ((const struct sockaddr_in *)&a)->sin_addr.s_addr;
#if CONFIG_LWIP_IPV6
    else if (a.ss_family == AF_INET6) memcpy(&ip, (const uint8_t *)&((const struct sockaddr_in6 *)&a)->sin6_addr + 12, sizeof(ip));
#endif
    if (ip == htonl(INADDR_LOOPBACK)) return WAY_RELAY;
    char ap[16] = "";
    if (rlp_net_hotspot_info(NULL, NULL, ap) && inet_addr(ap) == ip) return WAY_HOTSPOT;
    rlp_vpn_status_t v;
    rlp_vpn_get(&v);
    return v.ip[0] && inet_addr(v.ip) == ip ? WAY_TUNNEL : WAY_WIFI;
}

static void load_or_gen_pin(void) {
    char saved[RLP_WEB_PIN_MAX + 1U] = {0};
    if (rlp_sec_get_web_pin(saved, sizeof(saved))) {
        memcpy(s_admin_pin, saved, sizeof(s_admin_pin));
        memset(saved, 0, sizeof(saved));
        s_custom_pin = true;
    } else {
        uint32_t r = 0;
        rlp_vault_fill_random(&r, sizeof(r));
        snprintf(s_admin_pin, sizeof(s_admin_pin), "%06lu", (unsigned long)(r % 1000000U));
        s_custom_pin = false;
    }
    memset(s_sessions, 0, sizeof(s_sessions));
    s_pin_ready = true;
}

static void session_keep(int slot) {
    if (slot < 0 || rlp_vault_on()) return; /* It would lie in flash unencrypted */
    keep_t k;
    memcpy(k.token, s_sessions[slot].token, sizeof(k.token));
    memcpy(k.csrf, s_sessions[slot].csrf, sizeof(k.csrf));
    nvs_handle_t h;
    if (nvs_open(KEEP_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_blob(h, KEEP_KEY, &k, sizeof(k)) == ESP_OK) nvs_commit(h);
        nvs_close(h);
    }
    memset(&k, 0, sizeof(k));
}

static void session_take_back(void) {
    nvs_handle_t h;
    if (nvs_open(KEEP_NS, NVS_READWRITE, &h) != ESP_OK) return;
    keep_t k;
    size_t len = sizeof(k);
    const esp_err_t err = nvs_get_blob(h, KEEP_KEY, &k, &len);
    /* Only when it is gone for good: it must not open the page a second time. */
    if (err != ESP_ERR_NVS_NOT_FOUND && nvs_erase_key(h, KEEP_KEY) == ESP_OK && nvs_commit(h) == ESP_OK &&
        err == ESP_OK && len == sizeof(k) && k.token[32] == '\0' && k.csrf[32] == '\0' &&
        strlen(k.token) == 32U && strlen(k.csrf) == 32U) {
        memcpy(s_sessions[0].token, k.token, sizeof(k.token));
        memcpy(s_sessions[0].csrf, k.csrf, sizeof(k.csrf));
        s_sessions[0].start_us = esp_timer_get_time();
        s_sessions[0].expires_us = rlp_session_end(s_sessions[0].start_us);
        s_sessions[0].active = true;
    }
    memset(&k, 0, sizeof(k));
    nvs_close(h);
}

/* Called once at boot, before other tasks use the web server. */
void rlp_web_init_pin(void) {
    if (!s_srv_lock) s_srv_lock = xSemaphoreCreateRecursiveMutex();
    if (!s_one) s_one = xSemaphoreCreateMutex();
    if (s_pin_ready) return;
    load_or_gen_pin();
    session_take_back();
    /* A restart does not shorten the wait: it starts again. */
    rlp_pin_start(&s_guard, rlp_sec_get_pin_fails(), esp_timer_get_time());
}
/* The owner changed the PIN, at the board or signed in: also the way out of a long wait. */
void rlp_web_reload_pin(void) {
    load_or_gen_pin();
    if (s_guard.all != 0U) rlp_sec_set_pin_fails(0);
    rlp_pin_start(&s_guard, 0, 0);
}
void rlp_web_vault_opened(void) { load_or_gen_pin(); }
void rlp_web_forget_secrets(void) {
    mbedtls_platform_zeroize(s_admin_pin, sizeof(s_admin_pin));
    mbedtls_platform_zeroize(s_sessions, sizeof(s_sessions));
}
bool rlp_web_is_custom_pin(void) { return s_custom_pin; }
const char *rlp_web_get_admin_pin(void) { return s_admin_pin; }

static void gen_hex_token(char out[33]) {
    static const char kHex[] = "0123456789abcdef";
    uint8_t raw[16];
    rlp_vault_fill_random(raw, sizeof(raw));
    for (int i = 0; i < 16; ++i) {
        out[i * 2]     = kHex[(raw[i] >> 4) & 0x0F];
        out[i * 2 + 1] = kHex[raw[i] & 0x0F];
    }
    out[32] = '\0';
}

static bool ct_eq(const char *a, const char *b) {
    if (!a || !b) return false;
    size_t la = strlen(a), lb = strlen(b);
    if (la != lb || la == 0) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < la; ++i) diff |= (unsigned char)(a[i] ^ b[i]);
    return diff == 0;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static bool url_decode(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0 || !src) return false;
    size_t w = 0;
    for (size_t i = 0; src[i] != '\0'; ++i) {
        char c = src[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            int hi = hex_nibble(src[i + 1]);
            int lo = (hi >= 0) ? hex_nibble(src[i + 2]) : -1;
            if (hi < 0 || lo < 0) return false;
            c = (char)((hi << 4) | lo);
            if (c == '\0') return false;
            i += 2;
        }
        if (w + 1 >= cap) return false;
        dst[w++] = c;
    }
    dst[w] = '\0';
    return true;
}

static bool get_query_param(httpd_req_t *req, const char *key, char *out, size_t cap) {
    out[0] = '\0';
    size_t qlen = httpd_req_get_url_query_len(req);
    if (qlen == 0 || qlen > 384) return false;
    char *q = (char *)malloc(qlen + 1);
    char *raw = (char *)malloc(cap * 3U + 1U);
    if (!q || !raw) { free(q); free(raw); return false; }
    bool ok = (httpd_req_get_url_query_str(req, q, qlen + 1) == ESP_OK &&
               httpd_query_key_value(q, key, raw, cap * 3U + 1U) == ESP_OK &&
               url_decode(out, cap, raw));
    free(q);
    free(raw);
    return ok;
}

static void door_now(void);

static void send_json(httpd_req_t *req, const char *json, int code) {
    const char *st = (code == 400) ? "400 Bad Request"
                   : (code == 401) ? "401 Unauthorized"
                   : (code == 403) ? "403 Forbidden"
                   : (code == 404) ? "404 Not Found"
                   : (code == 409) ? "409 Conflict"
                   : (code == 429) ? "429 Too Many Requests"
                   : (code == 500) ? "500 Internal Server Error"
                   : "200 OK";
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_status(req, st);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_sendstr(req, json);
    door_now(); /* A restart can follow */
}

/* true: refused, because it would cut the connection of this page. */
static bool own_way(httpd_req_t *req, bool cuts) {
    if (cuts) send_json(req, "{\"ok\":false,\"msg\":\"This would cut your own connection. Do it at the board or over another way\"}", 409);
    return cuts;
}

static int find_valid_session(httpd_req_t *req, bool check_csrf) {
    char tok[48] = {0};
    if (httpd_req_get_hdr_value_str(req, "X-RLP-Token", tok, sizeof(tok)) != ESP_OK || tok[0] == '\0') {
        return -1;
    }
    char csrf[48] = {0};
    if (check_csrf) {
        if (httpd_req_get_hdr_value_str(req, "X-RLP-CSRF", csrf, sizeof(csrf)) != ESP_OK || csrf[0] == '\0') {
            return -1;
        }
    }
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < RLP_MAX_SESSIONS; ++i) {
        if (!s_sessions[i].active) continue;
        if (rlp_session_over(now, s_sessions[i].expires_us)) {
            memset(&s_sessions[i], 0, sizeof(s_sessions[i]));
            continue;
        }
        if (ct_eq(tok, s_sessions[i].token)) {
            if (check_csrf && !ct_eq(csrf, s_sessions[i].csrf)) return -1;
            s_sessions[i].expires_us = rlp_session_extend(now, s_sessions[i].start_us);
            return i;
        }
    }
    return -1;
}

static bool require_session(httpd_req_t *req, bool check_csrf) {
    if (find_valid_session(req, check_csrf) >= 0) return true;
    send_json(req, "{\"ok\":false,\"msg\":\"Auth required - enter the PIN\"}", 401);
    return false;
}

/* A locked board answers only what opens or erases it. */
static volatile int64_t s_used_ms;
uint32_t rlp_web_idle_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000 - s_used_ms); }

static bool require_auth(httpd_req_t *req, bool check_csrf) {
    if (!require_session(req, check_csrf)) return false;
    if (check_csrf) s_used_ms = esp_timer_get_time() / 1000; /* Reading goes on by itself in an open page */
    if (!rlp_destruct_is_locked()) return true;
    send_json(req, "{\"ok\":false,\"msg\":\"The board is locked\"}", 403);
    return false;
}

static char *read_body(httpd_req_t *req, size_t max_len, size_t *out_len) {
    if (req->content_len == 0 || req->content_len > max_len) return NULL;
    char *buf = (char *)malloc(req->content_len + 1);
    if (!buf) return NULL;
    size_t got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r <= 0) { free(buf); return NULL; }
        got += (size_t)r;
    }
    buf[got] = '\0';
    if (out_len) *out_len = got;
    return buf;
}

static bool parse_hex_color(const char *s, uint32_t *out) {
    if (!s) return false;
    if (s[0] == '#') s++;
    if (strlen(s) != 6) return false;
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 16);
    if (!end || *end != '\0') return false;
    *out = (uint32_t)(v & 0xFFFFFFU);
    return true;
}

static bool is_safe_repo_slug(const char *s) {
    if (!s || s[0] == '\0' || strlen(s) > 47) return false;
    for (const char *p = s; *p; ++p) {
        if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_' && *p != '.') return false;
    }
    return true;
}

static bool is_nvs_ns_blocked(const char *ns) {
    if (!ns || ns[0] == '\0') return true;
    return strncmp(ns, "rlp_", 4) == 0 ||
           strncmp(ns, "seer_", 5) == 0 ||
           strcmp(ns, "nvs.net80211") == 0;
}

static esp_err_t h_index(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "Content-Security-Policy", RLP_WEB_PAGE_CSP);
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    return httpd_resp_send(req, (const char *)k_web_page_gz, sizeof(k_web_page_gz));
}

static void send_auth_wait(httpd_req_t *req, uint32_t s) {
    char m[72];
    snprintf(m, sizeof(m), "{\"ok\":false,\"msg\":\"Too many wrong PINs. Wait %lu s\"}", (unsigned long)s);
    send_json(req, m, 429);
}

static esp_err_t h_auth(httpd_req_t *req) {
    int64_t now = esp_timer_get_time();
    const uint32_t who = peer_of(req), wait = rlp_pin_wait_s(&s_guard, who, now);
    if (wait > 0U) {
        send_auth_wait(req, wait);
        return ESP_OK;
    }
    char *body = read_body(req, 128, NULL);
    if (!body) { send_json(req, "{\"ok\":false,\"msg\":\"Bad request\"}", 400); return ESP_OK; }
    cJSON *root = cJSON_Parse(body);
    free(body);
    cJSON *p = root ? cJSON_GetObjectItem(root, "pin") : NULL;
    const char *pin = cJSON_IsString(p) ? p->valuestring : "";

    if (!ct_eq(pin, s_admin_pin)) {
        if (root) cJSON_Delete(root);
        /* Longer after each further wrong PIN, until a right one or a new PIN */
        const uint8_t before = s_guard.all;
        const uint32_t wait_s = rlp_pin_wrong(&s_guard, who, now);
        if (s_guard.all != before) rlp_sec_set_pin_fails(s_guard.all);
        if (wait_s > 0U) {
            const bool everybody = s_guard.all_until_us > now;
            rlp_log_event(RLP_LOG_WARN, "web", "Wrong PINs: sign-in locked for %lu s for %s", (unsigned long)wait_s,
                          everybody ? "everybody" : "one device");
            send_auth_wait(req, wait_s);
        } else {
            send_json(req, "{\"ok\":false,\"msg\":\"Invalid PIN\"}", 401);
        }
        return ESP_OK;
    }
    if (root) cJSON_Delete(root);

    if (s_guard.all != 0U) rlp_sec_set_pin_fails(0);
    rlp_pin_right(&s_guard, who);
    int slot = 0;
    for (int i = 0; i < RLP_MAX_SESSIONS; ++i) {
        if (!s_sessions[i].active) { slot = i; break; }
        if (s_sessions[i].expires_us < s_sessions[slot].expires_us) slot = i;
    }
    s_sessions[slot].active = true;
    s_sessions[slot].owner = false;
    s_sessions[slot].start_us = now;
    gen_hex_token(s_sessions[slot].token);
    gen_hex_token(s_sessions[slot].csrf);
    s_sessions[slot].expires_us = rlp_session_end(now);

    rlp_log_event(RLP_LOG_INFO, "web", "Admin session unlocked (slot %d)", slot);
    char resp[160];
    snprintf(resp, sizeof(resp),
             "{\"ok\":true,\"token\":\"%s\",\"csrf\":\"%s\",\"expiresIn\":%d}",
             s_sessions[slot].token, s_sessions[slot].csrf, RLP_SESSION_TTL_S);
    send_json(req, resp, 200);
    return ESP_OK;
}

static esp_err_t h_logout(httpd_req_t *req) {
    int slot = find_valid_session(req, true);
    if (slot >= 0) memset(&s_sessions[slot], 0, sizeof(s_sessions[slot]));
    send_json(req, "{\"ok\":true}", 200);
    return ESP_OK;
}

static void add_destruct(cJSON *root, const rlp_destruct_status_t *d, bool owner) {
    cJSON *ds = cJSON_AddObjectToObject(root, "destruct");
    cJSON_AddBoolToObject(ds, "code", d->code_set);
    cJSON_AddBoolToObject(ds, "remote", d->remote);
    cJSON_AddBoolToObject(ds, "decoy", d->decoy);
    cJSON_AddBoolToObject(ds, "card", d->card);
    cJSON_AddBoolToObject(ds, "disable", d->disable);
    cJSON_AddBoolToObject(ds, "deadLock", d->dead_lock);
    cJSON_AddBoolToObject(ds, "lockStart", d->lock_start);
    cJSON_AddBoolToObject(ds, "lockSleep", d->lock_sleep);
    cJSON_AddBoolToObject(ds, "screenLocked", d->locked);
    cJSON_AddBoolToObject(ds, "owner", owner);
    cJSON_AddNumberToObject(ds, "days", d->days);
    cJSON_AddNumberToObject(ds, "leftMin", d->left_min);
    cJSON_AddBoolToObject(ds, "warn", d->warn);
    cJSON_AddBoolToObject(ds, "grace", d->grace);
    cJSON_AddNumberToObject(ds, "graceS", d->grace_s);
}

static esp_err_t h_status(httpd_req_t *req) {
    const rlp_fw_meta_t *fw = rlp_update_get_meta();
    const rlp_config_t *cfg = rlp_cfg_get();
    const int slot = find_valid_session(req, false);
    const bool unlocked = slot >= 0;

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "authRequired", true);
    cJSON_AddBoolToObject(root, "locked", !unlocked);
    cJSON_AddStringToObject(root, "version", fw->version);

    char hex[10];
    cJSON *th = cJSON_AddObjectToObject(root, "theme");
    snprintf(hex, sizeof(hex), "#%06lx", (unsigned long)(cfg->theme_bg & 0xFFFFFFU));      cJSON_AddStringToObject(th, "bg", hex);
    snprintf(hex, sizeof(hex), "#%06lx", (unsigned long)(cfg->theme_surface & 0xFFFFFFU)); cJSON_AddStringToObject(th, "surface", hex);
    snprintf(hex, sizeof(hex), "#%06lx", (unsigned long)(cfg->theme_accent & 0xFFFFFFU));  cJSON_AddStringToObject(th, "accent", hex);
    snprintf(hex, sizeof(hex), "#%06lx", (unsigned long)(cfg->theme_text & 0xFFFFFFU));    cJSON_AddStringToObject(th, "text", hex);

    if (!unlocked) {
        char *out = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        send_json(req, out ? out : "{}", out ? 200 : 500);
        free(out);
        return ESP_OK;
    }

    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    if (rlp_destruct_is_locked()) {
        cJSON_AddBoolToObject(root, "boardLocked", true);
        add_destruct(root, &dst, false);
        char *lk = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        send_json(req, lk ? lk : "{}", lk ? 200 : 500);
        free(lk);
        return ESP_OK;
    }

    rlp_diag_refresh_metrics();
    const rlp_hw_info_t      *hw  = rlp_hw_get_info();
    const rlp_ota_status_t   *ota = rlp_update_get_status();
    const rlp_diag_report_t  *rep = rlp_diag_get_report();
    const rlp_storage_info_t *st  = rlp_storage_get_info();
    const rlp_boot_state_t   *bs  = rlp_sys_boot_state_get();
    const rlp_ota_txn_t      *txn = rlp_txn_get();
    rlp_key_info_t ki; rlp_crypto_get_key_info(&ki);
    rlp_net_status_t ns; rlp_net_get_status(&ns);
    rlp_gh_status_t gs; rlp_gh_get_status(&gs);
    rlp_inst_status_t ins; rlp_inst_get_status(&ins);

    cJSON_AddNumberToObject(root, "build", fw->build_number);
    cJSON_AddStringToObject(root, "commit", rlp_build_commit());
    cJSON_AddBoolToObject(root, "vault", rlp_vault_on()); /* While this page runs it is open */
    cJSON_AddNumberToObject(root, "vaultIdle", rlp_pref_get(RLP_PREF_VAULT_IDLE));
    cJSON_AddStringToObject(root, "board", g_board.id);
    cJSON_AddBoolToObject(root, "headless", RLP_HEADLESS);
    cJSON_AddNumberToObject(root, "rev", hw->chip_revision);
    cJSON_AddNumberToObject(root, "heap", rep->free_heap_bytes);
    cJSON_AddNumberToObject(root, "minHeap", rep->min_heap_bytes);
    cJSON_AddNumberToObject(root, "maxBlk", rep->largest_block_bytes);
    cJSON_AddNumberToObject(root, "uptime", rep->uptime_s);
    char health[16];
    cJSON_AddStringToObject(root, "health", rlp_plain_code(health, sizeof(health), rlp_diag_health_str(rep->overall), true));
    cJSON_AddNumberToObject(root, "bootCount", bs->boot_count);
    cJSON_AddNumberToObject(root, "fails", bs->consecutive_fails);
    cJSON_AddBoolToObject(root, "bootGate", rep->boot_gate_passed);
    cJSON_AddBoolToObject(root, "safeMode", rlp_sys_get_state() == RLP_SYS_SAFE_MODE);
    cJSON_AddStringToObject(root, "otaSlot", ota->active_slot);
    cJSON_AddNumberToObject(root, "otaUsedBytes", ota->active_used_bytes);
    cJSON_AddNumberToObject(root, "otaSizeBytes", ota->active_size_bytes);
    cJSON_AddNumberToObject(root, "otaUsedPct", ota->active_used_pct);
    cJSON_AddStringToObject(root, "altSlot", ota->alt_slot);
    cJSON_AddBoolToObject(root, "altValid", ota->alt_img_valid);
    cJSON_AddStringToObject(root, "altVer", ota->alt_version);
    cJSON_AddStringToObject(root, "txnState", rlp_txn_state_str(txn->state));
    cJSON_AddBoolToObject(root, "wifiConnected", ns.connected);
    cJSON_AddStringToObject(root, "ssid", ns.ssid);
    cJSON_AddStringToObject(root, "ip", ns.ip);
    cJSON_AddNumberToObject(root, "rssi", ns.rssi);
    cJSON_AddNumberToObject(root, "brightness", cfg->brightness);
    cJSON_AddNumberToObject(root, "bigMode", cfg->ui_big_mode);
    cJSON_AddNumberToObject(root, "webUi", cfg->web_ui_enabled);
    cJSON_AddNumberToObject(root, "way", way_of(req));
    cJSON_AddBoolToObject(root, "discrete", rlp_lcd_is_sleeping());
    cJSON_AddBoolToObject(root, "hasPubkey", ki.provisioned);
    cJSON_AddBoolToObject(root, "customPin", s_custom_pin);
    cJSON_AddBoolToObject(root, "allowUnsigned", rlp_sec_get_allow_unsigned_apps());
    /* The page looks through the app catalog by itself and has to know what fits this board. */
    int words = 0;
    while (words < (int)(sizeof(g_board.words) / sizeof(g_board.words[0])) && g_board.words[words]) words++;
    cJSON_AddStringToObject(root, "catalog", g_board.catalog);
    cJSON_AddItemToObject(root, "words", cJSON_CreateStringArray(g_board.words, words));
    cJSON_AddNumberToObject(root, "space", RLP_SPACE_SIZE);
    cJSON_AddBoolToObject(root, "swap", RLP_BOARD_TUNED);
    cJSON_AddBoolToObject(root, "privateMac", rlp_pref_get(RLP_PREF_PRIVATE_MAC) != 0U);
    cJSON_AddBoolToObject(root, "autoClock", rlp_pref_get(RLP_PREF_AUTO_CLOCK) != 0U);
    cJSON_AddBoolToObject(root, "bootCtrl", rlp_pref_get(RLP_PREF_BOOT_CTRL) != 0U);
    cJSON_AddBoolToObject(root, "steady", rlp_pref_get(RLP_PREF_STEADY) != 0U);
    cJSON_AddNumberToObject(root, "msgTime", rlp_pref_get(RLP_PREF_MSG_TIME));
    cJSON_AddBoolToObject(root, "startEye", rlp_pref_get(RLP_PREF_START_EYE) != 0U);
    cJSON_AddBoolToObject(root, "appWifi", rlp_pref_get(RLP_PREF_APP_WIFI) != 0U);
    cJSON_AddBoolToObject(root, "appBt", rlp_pref_get(RLP_PREF_APP_BT) != 0U);
    cJSON_AddBoolToObject(root, "rgb", RLP_HAS_RGB);
    cJSON_AddBoolToObject(root, "appLed", rlp_pref_get(RLP_PREF_APP_LED) != 0U);
    cJSON_AddNumberToObject(root, "appMon", rlp_pref_get(RLP_PREF_APP_MON));
    cJSON_AddNumberToObject(root, "appTouch", rlp_pref_get(RLP_PREF_APP_TOUCH));
    cJSON_AddNumberToObject(root, "autoStart", rlp_pref_get(RLP_PREF_AUTOSTART));
    cJSON_AddBoolToObject(root, "keepApps", rlp_pref_get(RLP_PREF_KEEP_APPS) != 0U);
    cJSON_AddBoolToObject(root, "sdOk", st->sd_ok);

    cJSON *rp = cJSON_AddObjectToObject(root, "repo");
    cJSON_AddStringToObject(rp, "owner", cfg->repo_owner);
    cJSON_AddStringToObject(rp, "repo", cfg->repo_name);
    cJSON_AddStringToObject(rp, "branch", cfg->repo_branch);
    cJSON_AddStringToObject(rp, "channel", cfg->release_channel);
    cJSON_AddNumberToObject(rp, "autoCheck", cfg->auto_check_updates);

    cJSON *gh = cJSON_AddObjectToObject(root, "gh");
    cJSON_AddStringToObject(gh, "status", gs.status_msg);
    cJSON_AddNumberToObject(gh, "rl", gs.rate_limit_remaining);
    cJSON_AddBoolToObject(gh, "updAvail", gs.update_available);
    cJSON_AddStringToObject(gh, "availTag", gs.available_tag);
    cJSON_AddBoolToObject(gh, "downloading", gs.downloading);
    cJSON_AddNumberToObject(gh, "dlPct", gs.download_pct);

    cJSON *sdi = cJSON_AddObjectToObject(root, "sdInstall");
    cJSON_AddBoolToObject(sdi, "busy", ins.busy);
    cJSON_AddNumberToObject(sdi, "pct", ins.pct);
    cJSON_AddStringToObject(sdi, "msg", ins.msg);

    add_destruct(root, &dst, s_sessions[slot].owner);

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    send_json(req, out ? out : "{}", out ? 200 : 500);
    free(out);
    return ESP_OK;
}

static esp_err_t h_logs(httpd_req_t *req) {
    if (!require_auth(req, false)) return ESP_OK;
    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(root, "logs");
    size_t n = rlp_log_count();
    for (size_t i = 0; i < n; ++i) {
        rlp_log_entry_t e;
        if (rlp_log_get(i, &e)) {
            char line[132];
            snprintf(line, sizeof(line), "[%lu][%s] %s", (unsigned long)e.uptime_ms, e.tag, e.msg);
            cJSON_AddItemToArray(arr, cJSON_CreateString(line));
        }
    }
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    send_json(req, out ? out : "{\"logs\":[]}", 200);
    free(out);
    return ESP_OK;
}

static esp_err_t h_diag(httpd_req_t *req) {
    if (!require_auth(req, false)) return ESP_OK;
    char *buf = (char *)malloc(3072);
    if (!buf) { send_json(req, "{\"ok\":false,\"msg\":\"OOM\"}", 500); return ESP_OK; }
    rlp_diag_export_text(buf, 3072);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"" RLP_BRAND_PROJECT "_diag.txt\"");
    httpd_resp_sendstr(req, buf);
    free(buf);
    return ESP_OK;
}

static esp_err_t h_wifi(httpd_req_t *req) {
    if (!require_auth(req, false)) return ESP_OK;
    rlp_wifi_ap_t *aps = (rlp_wifi_ap_t *)calloc(RLP_MAX_WIFI_SCAN, sizeof(rlp_wifi_ap_t));
    size_t nap = aps ? rlp_net_get_scan_results(aps, RLP_MAX_WIFI_SCAN) : 0;
    cJSON *root = cJSON_CreateObject();
    cJSON *a_arr = cJSON_AddArrayToObject(root, "aps");
    for (size_t i = 0; i < nap; ++i) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "ssid", aps[i].ssid);
        cJSON_AddNumberToObject(o, "rssi", aps[i].rssi);
        cJSON_AddBoolToObject(o, "open", aps[i].open);
        cJSON_AddItemToArray(a_arr, o);
    }
    free(aps);
    cJSON *s_arr = cJSON_AddArrayToObject(root, "saved");
    const rlp_config_t *cfg = rlp_cfg_get();
    for (uint8_t i = 0; i < cfg->saved_net_count; ++i) {
        cJSON_AddItemToArray(s_arr, cJSON_CreateString(cfg->saved_nets[i].ssid));
    }
    rlp_vpn_status_t v;
    rlp_vpn_get(&v);
    cJSON *jv = cJSON_AddObjectToObject(root, "vpn");
    cJSON_AddBoolToObject(jv, "set", v.state != RLP_VPN_NONE);
    cJSON_AddBoolToObject(jv, "on", v.state > RLP_VPN_OFF);
    cJSON_AddStringToObject(jv, "text", rlp_vpn_state_text(v.state));
    cJSON_AddStringToObject(jv, "ip", v.ip);
    cJSON_AddStringToObject(jv, "host", v.host);
    char link[RLP_RELAY_LINK_MAX], host[RLP_RELAY_HOST_MAX] = "";
    if (rlp_relay_link(link, host)) mbedtls_platform_zeroize(link, sizeof(link));
    cJSON *jr = cJSON_AddObjectToObject(root, "relay");
    cJSON_AddBoolToObject(jr, "set", rlp_relay_state() != RLP_RELAY_NONE);
    cJSON_AddBoolToObject(jr, "on", rlp_relay_is_on());
    cJSON_AddStringToObject(jr, "text", rlp_relay_state_text(rlp_relay_state()));
    cJSON_AddStringToObject(jr, "host", host);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    send_json(req, out ? out : "{\"aps\":[],\"saved\":[]}", 200);
    free(out);
    return ESP_OK;
}

static esp_err_t h_wifi_scan(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    esp_err_t err = rlp_net_start_scan();
    send_json(req, err == ESP_OK ? "{\"ok\":true}" : "{\"ok\":false}", err == ESP_OK ? 200 : 500);
    return ESP_OK;
}

/* Every way but the hotspot needs the Wi-Fi that the board is in. */
static bool needs_wifi(httpd_req_t *req) { return way_of(req) != WAY_HOTSPOT && rlp_net_is_connected(); }

static esp_err_t h_wifi_connect(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    if (own_way(req, needs_wifi(req))) return ESP_OK;
    char *body = read_body(req, 512, NULL);
    if (!body) { send_json(req, "{\"ok\":false}", 400); return ESP_OK; }
    cJSON *root = cJSON_Parse(body);
    free(body);
    cJSON *s = root ? cJSON_GetObjectItem(root, "ssid") : NULL;
    cJSON *p = root ? cJSON_GetObjectItem(root, "password") : NULL;
    if (cJSON_IsString(s) && s->valuestring[0]) {
        rlp_net_connect(s->valuestring, cJSON_IsString(p) ? p->valuestring : "", true);
        send_json(req, "{\"ok\":true}", 200);
    } else {
        send_json(req, "{\"ok\":false}", 400);
    }
    if (root) cJSON_Delete(root);
    return ESP_OK;
}

static esp_err_t h_wifi_disc(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    if (own_way(req, needs_wifi(req))) return ESP_OK;
    rlp_net_disconnect();
    send_json(req, "{\"ok\":true}", 200);
    return ESP_OK;
}

static esp_err_t h_wifi_forget(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    char *body = read_body(req, 256, NULL);
    if (!body) { send_json(req, "{\"ok\":false}", 400); return ESP_OK; }
    cJSON *root = cJSON_Parse(body);
    free(body);
    cJSON *s = root ? cJSON_GetObjectItem(root, "ssid") : NULL;
    rlp_net_status_t ns;
    rlp_net_get_status(&ns);
    if (cJSON_IsString(s) && own_way(req, needs_wifi(req) && strcmp(ns.ssid, s->valuestring) == 0)) {
        cJSON_Delete(root);
        return ESP_OK;
    }
    if (cJSON_IsString(s)) {
        rlp_cfg_remove_wifi(rlp_cfg_get(), s->valuestring);
        rlp_cfg_save_scrubbed();
        rlp_app_ui_request_refresh();
    }
    if (root) cJSON_Delete(root);
    send_json(req, "{\"ok\":true}", 200);
    return ESP_OK;
}

/* Another board. GET: the state. POST: {"host":"address"}, {"pin":"123456"}, {"send":"/sdcard/file"}, {"cancel":true} or {"leave":true} */
static esp_err_t h_peer(httpd_req_t *req) {
    const bool post = req->method == HTTP_POST;
    if (!require_auth(req, post)) return ESP_OK;
    if (post) {
        size_t blen = 0;
        char *body = read_body(req, 512, &blen);
        cJSON *root = body ? cJSON_Parse(body) : NULL;
        if (body) memset(body, 0, blen);
        free(body);
        const cJSON *host = cJSON_GetObjectItem(root, "host"), *pin = cJSON_GetObjectItem(root, "pin");
        const cJSON *send = cJSON_GetObjectItem(root, "send");
        const char *bad = NULL;
        if (cJSON_IsString(host)) {
            const esp_err_t e = rlp_peer_look(host->valuestring);
            if (e != ESP_OK) bad = e == ESP_ERR_NOT_FOUND ? "Connect Wi-Fi first" : e == ESP_ERR_INVALID_ARG ? "Enter an address, like 192.168.1.20" : "Busy: try again";
        } else if (cJSON_IsString(pin)) {
            const esp_err_t e = rlp_peer_sign_in(pin->valuestring);
            memset(pin->valuestring, 0, strlen(pin->valuestring));
            if (e != ESP_OK) bad = e == ESP_ERR_INVALID_ARG ? "Need 6 to 12 digits" : "Connect first";
        } else if (cJSON_IsString(send)) {
            if (!rlp_fm_path_ok(send->valuestring)) bad = "Invalid path";
            else if (rlp_peer_send(send->valuestring) != ESP_OK) bad = "Connect first";
        } else if (cJSON_IsTrue(cJSON_GetObjectItem(root, "cancel"))) {
            rlp_peer_cancel();
        } else if (cJSON_IsTrue(cJSON_GetObjectItem(root, "leave"))) {
            rlp_peer_leave();
        } else {
            bad = "Bad request";
        }
        cJSON_Delete(root);
        char out[96];
        snprintf(out, sizeof(out), "{\"ok\":%s,\"msg\":\"%s\"}", bad ? "false" : "true", bad ? bad : "");
        send_json(req, out, bad ? 400 : 200);
        return ESP_OK;
    }
    static const char *const kState[] = { "idle", "looking", "pin", "signin", "ready", "sending", "screen", "failed" };
    rlp_peer_status_t st;
    rlp_peer_get(&st);
    if (!st.host[0]) rlp_peer_last_host(st.host);
    char out[320]; /* The host, the certificate and the messages have no characters that JSON must escape */
    snprintf(out, sizeof(out), "{\"ok\":true,\"state\":\"%s\",\"host\":\"%s\",\"known\":%s,\"fp\":\"%s\",\"msg\":\"%s\",\"done\":%lu,\"total\":%lu}",
             kState[st.state], st.host, st.known ? "true" : "false", st.fp, st.msg, (unsigned long)st.done, (unsigned long)st.total);
    send_json(req, out, 200);
    return ESP_OK;
}

/* {"conf":"text of a WireGuard file"}, {"on":true} or {"forget":true}. The private key is never sent back. */
static esp_err_t h_vpn(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    size_t blen = 0;
    char *body = read_body(req, 2048, &blen);
    cJSON *root = body ? cJSON_Parse(body) : NULL;
    if (body) memset(body, 0, blen);
    free(body);
    cJSON *conf = cJSON_GetObjectItem(root, "conf"), *on = cJSON_GetObjectItem(root, "on");
    const char *bad = NULL;
    if (own_way(req, way_of(req) == WAY_TUNNEL && !cJSON_IsTrue(on))) {
        if (cJSON_IsString(conf)) memset(conf->valuestring, 0, strlen(conf->valuestring));
        cJSON_Delete(root);
        return ESP_OK;
    }
    if (cJSON_IsString(conf)) {
        bad = strlen(conf->valuestring) > RLP_VPN_CONF_MAX ? "This text is too long" : rlp_vpn_set_conf(conf->valuestring);
        memset(conf->valuestring, 0, strlen(conf->valuestring));
    } else if (cJSON_IsBool(on)) {
        if (rlp_vpn_enable(cJSON_IsTrue(on)) != ESP_OK) bad = "Not saved";
    } else if (cJSON_IsTrue(cJSON_GetObjectItem(root, "forget"))) {
        if (rlp_vpn_forget() != ESP_OK) bad = "Not saved";
    } else {
        bad = "Bad request";
    }
    cJSON_Delete(root);
    char out[128];
    snprintf(out, sizeof(out), "{\"ok\":%s,\"msg\":\"%s\"}", bad ? "false" : "true", bad ? bad : "Saved");
    send_json(req, out, bad ? 400 : 200);
    return ESP_OK;
}

/* {"host":"address"}: saves it with a new key. {"on":true}, {"forget":true}. {"link":true}: the address for a browser */
static esp_err_t h_relay(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    char *body = read_body(req, 256, NULL);
    cJSON *root = body ? cJSON_Parse(body) : NULL;
    free(body);
    cJSON *host = cJSON_GetObjectItem(root, "host"), *on = cJSON_GetObjectItem(root, "on");
    const char *bad = NULL;
    if (own_way(req, way_of(req) == WAY_RELAY && !cJSON_IsTrue(on) && !cJSON_IsTrue(cJSON_GetObjectItem(root, "link")))) {
        cJSON_Delete(root);
        return ESP_OK;
    }
    if (cJSON_IsString(host)) bad = rlp_relay_set(host->valuestring);
    else if (cJSON_IsBool(on)) bad = rlp_relay_enable(cJSON_IsTrue(on)) == ESP_OK ? NULL : "Not saved";
    else if (cJSON_IsTrue(cJSON_GetObjectItem(root, "forget"))) bad = rlp_relay_forget() == ESP_OK ? NULL : "Not saved";
    else if (!cJSON_IsTrue(cJSON_GetObjectItem(root, "link"))) bad = "Bad request";
    cJSON_Delete(root);
    char link[RLP_RELAY_LINK_MAX] = "", out[RLP_RELAY_LINK_MAX + 64U];
    if (!bad) rlp_relay_link(link, NULL);
    snprintf(out, sizeof(out), "{\"ok\":%s,\"msg\":\"%s\",\"link\":\"%s\"}", bad ? "false" : "true", bad ? bad : "Saved", link);
    send_json(req, out, bad ? 400 : 200);
    mbedtls_platform_zeroize(link, sizeof(link));
    mbedtls_platform_zeroize(out, sizeof(out));
    return ESP_OK;
}

static esp_err_t h_hotspot_get(httpd_req_t *req) {
    if (!require_auth(req, false)) return ESP_OK;
    rlp_ap_cfg_t c;
    rlp_net_hotspot_cfg(&c);
    bool on = rlp_net_hotspot_info(NULL, NULL, NULL);
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "name", c.name);
    cJSON_AddStringToObject(root, "pass", c.pass);
    cJSON_AddBoolToObject(root, "hidden", c.hidden);
    cJSON_AddBoolToObject(root, "on", on);
    memset(&c, 0, sizeof(c));
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    send_json(req, out ? out : "{\"ok\":false}", out ? 200 : 500);
    if (out) {
        memset(out, 0, strlen(out));
        free(out);
    }
    return ESP_OK;
}

static esp_err_t h_hotspot_post(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    if (own_way(req, way_of(req) == WAY_HOTSPOT)) return ESP_OK;
    size_t blen = 0;
    char *body = read_body(req, 512, &blen);
    if (!body) { send_json(req, "{\"ok\":false,\"msg\":\"Bad request\"}", 400); return ESP_OK; }
    cJSON *root = cJSON_Parse(body);
    memset(body, 0, blen);
    free(body);
    if (!cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        send_json(req, "{\"ok\":false,\"msg\":\"Bad request\"}", 400);
        return ESP_OK;
    }
    cJSON *jn = cJSON_GetObjectItem(root, "name");
    cJSON *jp = cJSON_GetObjectItem(root, "pass");
    cJSON *jh = cJSON_GetObjectItem(root, "hidden");
    const char *name = cJSON_IsString(jn) ? jn->valuestring : NULL;
    const char *pass = cJSON_IsString(jp) ? jp->valuestring : NULL;
    int hidden = cJSON_IsBool(jh) ? (cJSON_IsTrue(jh) ? 1 : 0) : -1;
    esp_err_t err = rlp_net_hotspot_set(name, pass, hidden);
    if (jp && cJSON_IsString(jp) && jp->valuestring) {
        memset(jp->valuestring, 0, strlen(jp->valuestring));
    }
    cJSON_Delete(root);
    if (err == ESP_ERR_INVALID_ARG) {
        send_json(req, "{\"ok\":false,\"msg\":\"Name 1-32, password 8-63 characters\"}", 400);
        return ESP_OK;
    }
    if (err != ESP_OK) {
        send_json(req, "{\"ok\":false,\"msg\":\"Could not save\"}", 500);
        return ESP_OK;
    }
    bool on = rlp_net_hotspot_info(NULL, NULL, NULL);
    rlp_app_ui_request_refresh();
    send_json(req, on ? "{\"ok\":true,\"msg\":\"Saved. The hotspot starts again, join it once more\"}"
                      : "{\"ok\":true,\"msg\":\"Saved\"}", 200);
    return ESP_OK;
}

static esp_err_t h_gh_rels(httpd_req_t *req) {
    if (!require_auth(req, false)) return ESP_OK;
    rlp_gh_release_t *rel = (rlp_gh_release_t *)malloc(sizeof(*rel));
    size_t nr = rel ? rlp_gh_release_count() : 0;
    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(root, "releases");
    for (size_t i = 0; i < nr && rlp_gh_get_release(i, rel); ++i) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "tag", rel->tag);
        cJSON_AddBoolToObject(o, "pre", rel->prerelease);
        cJSON_AddNumberToObject(o, "size", rel->asset_size);
        cJSON_AddBoolToObject(o, "hasManifest", rel->manifest_url[0] != '\0');
        cJSON_AddBoolToObject(o, "hasSig", rel->sig_url[0] != '\0');
        cJSON_AddStringToObject(o, "notes", rel->notes);
        cJSON_AddItemToArray(arr, o);
    }
    free(rel);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    send_json(req, out ? out : "{\"releases\":[]}", 200);
    free(out);
    return ESP_OK;
}

static esp_err_t h_gh_action(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    char *body = read_body(req, 256, NULL);
    if (!body) { send_json(req, "{\"ok\":false}", 400); return ESP_OK; }
    cJSON *root = cJSON_Parse(body);
    free(body);
    cJSON *act = root ? cJSON_GetObjectItem(root, "action") : NULL;
    const char *a = cJSON_IsString(act) ? act->valuestring : "";
    bool ok = true;
    const char *msg = "OK";
    if (strcmp(a, "test") == 0)          { ok = rlp_gh_trigger_async(1); msg = ok ? "Testing API..." : "Busy/offline"; }
    else if (strcmp(a, "releases") == 0) { ok = rlp_gh_trigger_async(2); msg = ok ? "Fetching..." : "Busy/offline"; }
    else if (strcmp(a, "check") == 0)    { ok = rlp_gh_trigger_async(3); msg = ok ? "Checking..." : "Busy/offline"; }
    else if (strcmp(a, "remind") == 0)   { rlp_gh_remind_later(); msg = "Deferred"; }
    else if (strcmp(a, "decline") == 0)  { rlp_gh_decline_update(); msg = "Declined"; }
    else if (strcmp(a, "cancel") == 0)   { rlp_gh_cancel_download(); msg = "Cancelling..."; }
    else if (strcmp(a, "update_now") == 0) {
        rlp_gh_release_t rel;
        if (rlp_gh_get_pending_release(&rel)) {
            esp_err_t err = rlp_gh_start_download_install(&rel, false);
            ok = (err == ESP_OK);
            msg = ok ? "Update started" : err == ESP_ERR_NOT_ALLOWED ? "No update key: confirm at the board" : "Busy";
        } else { ok = false; msg = "No pending update"; }
    } else { ok = false; msg = "Unknown action"; }
    if (root) cJSON_Delete(root);
    char resp[96];
    snprintf(resp, sizeof(resp), "{\"ok\":%s,\"msg\":\"%s\"}", ok ? "true" : "false", msg);
    send_json(req, resp, ok ? 200 : 400);
    return ESP_OK;
}

static esp_err_t h_settings(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    char *body = read_body(req, 1024, NULL);
    if (!body) { send_json(req, "{\"ok\":false}", 400); return ESP_OK; }
    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!cJSON_IsObject(root)) { if (root) cJSON_Delete(root); send_json(req, "{\"ok\":false}", 400); return ESP_OK; }

    rlp_config_t *cfg = rlp_cfg_get();
    cJSON *it;
    bool save_cfg = false;
    /* A random PIN shows only at the board: from outside it would lock the visitor out. */
    const way_in_t way = way_of(req);
    const cJSON *web = cJSON_GetObjectItem(root, "webUi"), *rnd = cJSON_GetObjectItem(root, "clearWebPin");
    if (own_way(req, (cJSON_IsNumber(web) && web->valuedouble == 0) ||
                     (cJSON_IsNumber(rnd) && rnd->valuedouble != 0 && (way == WAY_TUNNEL || way == WAY_RELAY)))) {
        cJSON_Delete(root);
        return ESP_OK;
    }
    if ((it = cJSON_GetObjectItem(root, "discrete")) && cJSON_IsNumber(it)) {
        bool on = (it->valuedouble != 0);
        rlp_lcd_set_sleep(on);
        if (on) rlp_hw_set_rgb(false, false, false);
    }
    if ((it = cJSON_GetObjectItem(root, "brightness")) && cJSON_IsNumber(it)) {
        int b = (int)it->valuedouble;
        if (b < 25) b = 25;
        if (b > 255) b = 255;
        cfg->brightness = (uint8_t)b;
        rlp_lcd_set_brightness(cfg->brightness);
        save_cfg = true;
    }
    if ((it = cJSON_GetObjectItem(root, "bigMode")) && cJSON_IsNumber(it))   { cfg->ui_big_mode = it->valuedouble ? 1 : 0; save_cfg = true; }
    if ((it = cJSON_GetObjectItem(root, "webUi")) && cJSON_IsNumber(it))     { cfg->web_ui_enabled = it->valuedouble ? 1 : 0; save_cfg = true; }
    if ((it = cJSON_GetObjectItem(root, "autoCheck")) && cJSON_IsNumber(it)) {
        uint8_t want = it->valuedouble ? 1 : 0;
        if (want && (!cfg->repo_owner[0] || !cfg->repo_name[0])) {
            cJSON_Delete(root);
            send_json(req, "{\"ok\":false,\"msg\":\"Configure repo first\"}", 400);
            return ESP_OK;
        }
        cfg->auto_check_updates = want;
        save_cfg = true;
    }
    if ((it = cJSON_GetObjectItem(root, "repoOwner")) && cJSON_IsString(it) && is_safe_repo_slug(it->valuestring)) {
        snprintf(cfg->repo_owner, sizeof(cfg->repo_owner), "%.31s", it->valuestring); save_cfg = true;
    }
    if ((it = cJSON_GetObjectItem(root, "repoName")) && cJSON_IsString(it) && is_safe_repo_slug(it->valuestring)) {
        snprintf(cfg->repo_name, sizeof(cfg->repo_name), "%.47s", it->valuestring); save_cfg = true;
    }
    if ((it = cJSON_GetObjectItem(root, "repoBranch")) && cJSON_IsString(it) && is_safe_repo_slug(it->valuestring)) {
        snprintf(cfg->repo_branch, sizeof(cfg->repo_branch), "%.23s", it->valuestring); save_cfg = true;
    }
    if ((it = cJSON_GetObjectItem(root, "channel")) && cJSON_IsString(it)) {
        if (strcmp(it->valuestring, "stable") == 0 || strcmp(it->valuestring, "beta") == 0 || strcmp(it->valuestring, "dev") == 0) {
            snprintf(cfg->release_channel, sizeof(cfg->release_channel), "%s", it->valuestring); save_cfg = true;
        }
    }
    if ((it = cJSON_GetObjectItem(root, "pat")) && cJSON_IsString(it) && it->valuestring[0]) {
        rlp_sec_set_github_token(it->valuestring);
    }
    if ((it = cJSON_GetObjectItem(root, "webPin")) && cJSON_IsString(it)) {
        esp_err_t pe = rlp_sec_set_web_pin(it->valuestring);
        cJSON_Delete(root);
        if (pe == ESP_OK) { rlp_web_reload_pin(); send_json(req, "{\"ok\":true,\"msg\":\"PIN updated\"}", 200); }
        else send_json(req, "{\"ok\":false,\"msg\":\"Need 6 to 12 digits\"}", 400);
        return ESP_OK;
    }
    if ((it = cJSON_GetObjectItem(root, "clearWebPin")) && cJSON_IsNumber(it) && it->valuedouble != 0) {
        rlp_sec_clear_web_pin();
        rlp_web_reload_pin();
        cJSON_Delete(root);
        rlp_app_ui_request_refresh();
        send_json(req, "{\"ok\":true,\"msg\":\"Random PIN active\"}", 200);
        return ESP_OK;
    }
    uint32_t col = 0;
    if ((it = cJSON_GetObjectItem(root, "themeBg")) && cJSON_IsString(it) && parse_hex_color(it->valuestring, &col))      { cfg->theme_bg = col; save_cfg = true; }
    if ((it = cJSON_GetObjectItem(root, "themeSurface")) && cJSON_IsString(it) && parse_hex_color(it->valuestring, &col)) { cfg->theme_surface = col; save_cfg = true; }
    if ((it = cJSON_GetObjectItem(root, "themeAccent")) && cJSON_IsString(it) && parse_hex_color(it->valuestring, &col))  { cfg->theme_accent = col; save_cfg = true; }
    if ((it = cJSON_GetObjectItem(root, "themeText")) && cJSON_IsString(it) && parse_hex_color(it->valuestring, &col))    { cfg->theme_text = col; save_cfg = true; }
    bool priv_changed = false;
    bool refresh_ui = false;
    if ((it = cJSON_GetObjectItem(root, "privateMac")) && cJSON_IsNumber(it)) {
        uint32_t want = it->valuedouble ? 1U : 0U;
        if (rlp_pref_get(RLP_PREF_PRIVATE_MAC) != want) {
            rlp_pref_set(RLP_PREF_PRIVATE_MAC, want);
            priv_changed = true;
        }
        refresh_ui = true;
    }
    if ((it = cJSON_GetObjectItem(root, "autoClock")) && cJSON_IsNumber(it)) {
        rlp_pref_set(RLP_PREF_AUTO_CLOCK, it->valuedouble ? 1U : 0U);
        rlp_http_clock_changed();
        refresh_ui = true;
    }
    static const struct { const char *key; rlp_pref_t pref; } kFlags[] = {
        { "keepApps", RLP_PREF_KEEP_APPS }, { "startEye", RLP_PREF_START_EYE },
        { "appWifi", RLP_PREF_APP_WIFI }, { "appBt", RLP_PREF_APP_BT },
        { "bootCtrl", RLP_PREF_BOOT_CTRL }, { "steady", RLP_PREF_STEADY },
        { "appLed", RLP_PREF_APP_LED }, { "appTouch", RLP_PREF_APP_TOUCH },
    };
    for (size_t i = 0; i < sizeof(kFlags) / sizeof(kFlags[0]); ++i) {
        it = cJSON_GetObjectItem(root, kFlags[i].key);
        if (!it || !cJSON_IsNumber(it)) continue;
        rlp_pref_set(kFlags[i].pref, it->valuedouble ? 1U : 0U);
        refresh_ui = true;
    }
    it = cJSON_GetObjectItem(root, "autoStart");
    if (it && cJSON_IsNumber(it) && it->valuedouble >= 0 && it->valuedouble <= 60) {
        rlp_pref_set(RLP_PREF_AUTOSTART, (uint32_t)it->valuedouble);
        refresh_ui = true;
    }
    it = cJSON_GetObjectItem(root, "msgTime");
    if (it && cJSON_IsNumber(it) && it->valuedouble >= 0 && it->valuedouble <= 2) {
        rlp_pref_set(RLP_PREF_MSG_TIME, (uint32_t)it->valuedouble);
        refresh_ui = true;
    }
    it = cJSON_GetObjectItem(root, "appMon");
    if (it && cJSON_IsNumber(it) && it->valuedouble >= 0 && it->valuedouble <= RLP_APP_MON_NET) {
        rlp_pref_set(RLP_PREF_APP_MON, (uint32_t)it->valuedouble);
        refresh_ui = true;
    }
    cJSON_Delete(root);
    if (save_cfg) { rlp_cfg_save(); refresh_ui = true; }
    if (refresh_ui) rlp_app_ui_request_refresh();
    /* Changing it now would leave the network, and the board could get another address. */
    send_json(req, priv_changed ? "{\"ok\":true,\"msg\":\"Saved. The private address changes at the next restart\"}" : "{\"ok\":true}", 200);
    return ESP_OK;
}

static esp_err_t h_files(httpd_req_t *req) {
    if (!require_auth(req, false)) return ESP_OK;
    rlp_storage_refresh();
    rlp_file_entry_t *fl = (rlp_file_entry_t *)calloc(RLP_FILE_MAX_LIST, sizeof(rlp_file_entry_t));
    size_t nf = fl ? rlp_storage_list_dir("/storage", fl, RLP_FILE_MAX_LIST) : 0;
    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(root, "files");
    for (size_t i = 0; i < nf; ++i) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", fl[i].name);
        cJSON_AddNumberToObject(o, "size", fl[i].size_bytes);
        cJSON_AddItemToArray(arr, o);
    }
    free(fl);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    send_json(req, out ? out : "{\"files\":[]}", 200);
    free(out);
    return ESP_OK;
}

static esp_err_t h_file_del(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    char *body = read_body(req, 256, NULL);
    if (!body) { send_json(req, "{\"ok\":false}", 400); return ESP_OK; }
    cJSON *root = cJSON_Parse(body);
    free(body);
    cJSON *n = root ? cJSON_GetObjectItem(root, "name") : NULL;
    bool ok = false;
    const char *msg = "Bad filename";
    if (cJSON_IsString(n) && n->valuestring[0] &&
        !strstr(n->valuestring, "..") && !strchr(n->valuestring, '/') && !strchr(n->valuestring, '\\')) {
        char full[128];
        snprintf(full, sizeof(full), "/storage/%.64s", n->valuestring);
        if (rlp_storage_is_protected(full)) msg = "Protected file";
        else { ok = (rlp_storage_delete(full) == ESP_OK); msg = ok ? "Deleted" : "Delete failed"; }
    }
    if (root) cJSON_Delete(root);
    char resp[96];
    snprintf(resp, sizeof(resp), "{\"ok\":%s,\"msg\":\"%s\"}", ok ? "true" : "false", msg);
    send_json(req, resp, ok ? 200 : 400);
    return ESP_OK;
}

static esp_err_t h_pubkey(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    size_t len = 0;
    char *pem = read_body(req, 2048, &len);
    if (!pem) { send_json(req, "{\"ok\":false,\"msg\":\"Empty/oversized key\"}", 400); return ESP_OK; }
    char fp_prefix[17] = {0};
    esp_err_t err = rlp_crypto_stage_pending_pubkey(pem, len, fp_prefix, sizeof(fp_prefix));
    free(pem);
    if (err == ESP_OK) {
        rlp_app_ui_request_refresh();
        char resp[144];
        snprintf(resp, sizeof(resp), "{\"ok\":true,\"fingerprint\":\"%s\",\"msg\":\"Staged: approve it at the board\"}", fp_prefix);
        send_json(req, resp, 200);
    } else {
        send_json(req, "{\"ok\":false,\"msg\":\"Key rejected\"}", 400);
    }
    return ESP_OK;
}

static esp_err_t h_destruct(httpd_req_t *req) {
    if (!require_session(req, true)) return ESP_OK;
    size_t blen = 0;
    char *body = read_body(req, 256, &blen);
    if (!body) { send_json(req, "{\"ok\":false,\"msg\":\"Bad request\"}", 400); return ESP_OK; }
    cJSON *root = cJSON_Parse(body);
    memset(body, 0, blen);
    free(body);

    cJSON *jop = root ? cJSON_GetObjectItem(root, "op") : NULL;
    cJSON *jc = root ? cJSON_GetObjectItem(root, "code") : NULL;
    const char *op = cJSON_IsString(jop) ? jop->valuestring : "";
    const char *code = cJSON_IsString(jc) ? jc->valuestring : "";

    const int slot = find_valid_session(req, true);
    rlp_web_session_t *me = slot >= 0 ? &s_sessions[slot] : NULL;
    esp_err_t err = ESP_ERR_INVALID_ARG;
    const char *ok_msg = "Done";
    bool bad_op = false;
    if (strcmp(op, "checkin") == 0) {
        err = code[0] == '\0' && me && me->owner ? rlp_destruct_check_in_known() : rlp_destruct_check_in_web(code);
        if (err == ESP_OK && me) me->owner = true;
        ok_msg = "Checked in";
    } else if (strcmp(op, "fire") == 0) {
        err = rlp_destruct_fire(code, true);
        ok_msg = "Erasing in 1 s";
    } else if (strcmp(op, "lock") == 0) {
        err = rlp_destruct_lock();
        for (int i = 0; i < RLP_MAX_SESSIONS; ++i) s_sessions[i].owner = false;
        ok_msg = "The board is locked";
    } else if (strcmp(op, "unlock") == 0) {
        err = rlp_destruct_unlock(code, false);
        if (err == ESP_OK && me) me->owner = true;
        ok_msg = "The board is open";
    } else {
        bad_op = true;
    }

    if (jc && cJSON_IsString(jc) && jc->valuestring) {
        memset(jc->valuestring, 0, strlen(jc->valuestring));
    }
    if (root) cJSON_Delete(root);

    if (bad_op) {
        send_json(req, "{\"ok\":false,\"msg\":\"Bad op\"}", 400);
        return ESP_OK;
    }
    if (err == ESP_OK) {
        char resp[64];
        snprintf(resp, sizeof(resp), "{\"ok\":true,\"msg\":\"%s\"}", ok_msg);
        send_json(req, resp, 200);
    } else if (err == ESP_ERR_INVALID_ARG) {
        send_json(req, "{\"ok\":false,\"msg\":\"Use 6-12 varied digits\"}", 400);
    } else if (err == ESP_ERR_NOT_FOUND) {
        send_json(req, "{\"ok\":false,\"msg\":\"No code set\"}", 400);
    } else if (err == ESP_ERR_INVALID_CRC) {
        send_json(req, "{\"ok\":false,\"msg\":\"Wrong code\"}", 401);
    } else if (err == ESP_ERR_NOT_ALLOWED) {
        send_json(req, "{\"ok\":false,\"msg\":\"Erasing from here is off\"}", 403);
    } else if (err == ESP_ERR_INVALID_STATE) {
        rlp_destruct_status_t dst;
        rlp_destruct_get(&dst);
        char resp[80];
        if (dst.locked_s > 0U) {
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"msg\":\"Wait %lu s\"}",
                     (unsigned long)dst.locked_s);
        } else {
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"msg\":\"Too many wrong codes\"}");
        }
        send_json(req, resp, 429);
    } else {
        send_json(req, "{\"ok\":false,\"msg\":\"Failed\"}", 400);
    }
    return ESP_OK;
}

static esp_err_t h_system(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    char *body = read_body(req, 256, NULL);
    if (!body) { send_json(req, "{\"ok\":false}", 400); return ESP_OK; }
    cJSON *root = cJSON_Parse(body);
    free(body);
    cJSON *act = root ? cJSON_GetObjectItem(root, "action") : NULL;
    const char *a = cJSON_IsString(act) ? act->valuestring : "";
    if (strcmp(a, "backup") == 0) {
        esp_err_t e = rlp_cfg_backup_to_storage();
        send_json(req, e == ESP_OK ? "{\"ok\":true,\"msg\":\"Config backed up\"}" : "{\"ok\":false,\"msg\":\"Backup failed\"}", e == ESP_OK ? 200 : 500);
    } else if (strcmp(a, "restore") == 0) {
        esp_err_t e = rlp_cfg_restore_from_storage();
        if (rlp_cfg_get()->web_ui_enabled == 0U) { /* An old backup must not switch this page off */
            rlp_cfg_get()->web_ui_enabled = 1;
            rlp_cfg_save();
        }
        if (e == ESP_OK) rlp_app_ui_request_display_sync();
        send_json(req, e == ESP_OK ? "{\"ok\":true,\"msg\":\"Restored\"}" : "{\"ok\":false,\"msg\":\"No backup\"}", e == ESP_OK ? 200 : 400);
    } else if (strcmp(a, "clear_logs") == 0) {
        rlp_diag_clear_traces();
        send_json(req, "{\"ok\":true,\"msg\":\"Logs cleared\"}", 200);
    } else if (strcmp(a, "clear_pat") == 0) {
        rlp_sec_clear_github_token();
        rlp_app_ui_request_refresh();
        send_json(req, "{\"ok\":true,\"msg\":\"PAT cleared\"}", 200);
    } else if (strcmp(a, "defaults") == 0 && own_way(req, needs_wifi(req))) {
        /* It forgets the network and the PIN */
    } else if (strcmp(a, "defaults") == 0) {
        rlp_cfg_reset_defaults();
        rlp_sec_clear_github_token();
        rlp_sec_clear_web_pin();
        rlp_web_reload_pin();
        rlp_lcd_set_brightness(rlp_cfg_get()->brightness);
        rlp_app_ui_request_display_sync();
        send_json(req, "{\"ok\":true,\"msg\":\"Defaults restored\"}", 200);
    } else if (strcmp(a, "rollback") == 0) {
        esp_err_t e = rlp_update_rollback_and_reboot();
        send_json(req, e == ESP_OK ? "{\"ok\":true,\"msg\":\"Rolling back\"}" : "{\"ok\":false,\"msg\":\"No valid alt OTA\"}", e == ESP_OK ? 200 : 400);
    } else if (strcmp(a, "safe_mode") == 0 && own_way(req, true)) {
        /* Recovery has no Wi-Fi */
    } else if (strcmp(a, "safe_mode") == 0) {
        send_json(req, "{\"ok\":true,\"msg\":\"Rebooting into safe mode\"}", 200);
        vTaskDelay(pdMS_TO_TICKS(200));
        rlp_sys_request_safe_mode("web_ui");
    } else if ((strcmp(a, "vault_lock") == 0 || strcmp(a, "reboot") == 0) && own_way(req, rlp_vault_on())) {
        /* After the restart, Wi-Fi waits for the passphrase at the board */
    } else if (strcmp(a, "vault_lock") == 0) {
        if (!rlp_vault_on()) {
            send_json(req, "{\"ok\":false,\"msg\":\"The vault is off\"}", 400);
        } else if (!rlp_update_claim_op(RLP_FLASH_OP_SWITCH)) {
            send_json(req, "{\"ok\":false,\"msg\":\"Wait for the current job\"}", 409);
        } else {
            send_json(req, "{\"ok\":true,\"msg\":\"Locking\"}", 200);
            vTaskDelay(pdMS_TO_TICKS(200));
            rlp_sys_safe_restart("vault locked"); /* It is locked after every start */
        }
    } else if (strcmp(a, "terminate") == 0 && !cJSON_IsTrue(cJSON_GetObjectItem(root, "confirm"))) {
        send_json(req, "{\"ok\":false,\"msg\":\"Confirm it first\"}", 400);
    } else if (strcmp(a, "terminate") == 0) {
        /* The only action that may cut the way of the visitor: it is asked for by name and confirmed. */
        const way_in_t way = way_of(req);
        send_json(req, "{\"ok\":true,\"msg\":\"Connection terminated\"}", 200);
        memset(s_sessions, 0, sizeof(s_sessions));
        vTaskDelay(pdMS_TO_TICKS(400)); /* The answer has to arrive first */
        rlp_log_event(RLP_LOG_INFO, "web", "Connection terminated from the web page");
        if (way == WAY_RELAY) rlp_relay_enable(false);
        else if (way == WAY_TUNNEL) rlp_vpn_enable(false);
        else if (way == WAY_HOTSPOT) rlp_pref_set(RLP_PREF_HOTSPOT, 0U); /* The service loop stops it */
        else rlp_net_disconnect();
        rlp_app_ui_request_refresh();
    } else if (strcmp(a, "reboot") == 0) {
        send_json(req, "{\"ok\":true,\"msg\":\"Rebooting\"}", 200);
        session_keep(find_valid_session(req, true));
        vTaskDelay(pdMS_TO_TICKS(200));
        rlp_sys_safe_restart("web_ui");
    } else {
        send_json(req, "{\"ok\":false,\"msg\":\"Unknown\"}", 400);
    }
    if (root) cJSON_Delete(root);
    return ESP_OK;
}

/* ---- SD file manager endpoints ---- */

static esp_err_t h_fs_list(httpd_req_t *req) {
    if (!require_auth(req, false)) return ESP_OK;
    char *path = (char *)malloc(RLP_FM_PATH_MAX + 1U);
    if (!path) { send_json(req, "{\"ok\":false,\"msg\":\"OOM\"}", 500); return ESP_OK; }
    if (!get_query_param(req, "path", path, RLP_FM_PATH_MAX + 1U) || !path[0]) {
        strcpy(path, "/sdcard");
    }
    char first_s[16] = {0};
    size_t first = get_query_param(req, "first", first_s, sizeof(first_s))
                 ? (size_t)strtoul(first_s, NULL, 10) : 0;
    if (!rlp_fm_path_ok(path)) {
        free(path);
        send_json(req, "{\"ok\":false,\"msg\":\"Invalid path\"}", 400);
        return ESP_OK;
    }
    if (!rlp_storage_sd_available()) {
        free(path);
        send_json(req, "{\"ok\":false,\"msg\":\"No SD card\"}", 404);
        return ESP_OK;
    }
    rlp_fm_entry_t *ents = (rlp_fm_entry_t *)calloc(20, sizeof(*ents));
    size_t total = 0;
    size_t n = ents ? rlp_fm_list(path, first, ents, 20, false, &total) : 0;
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "path", path);
    cJSON_AddNumberToObject(root, "first", (double)first);
    cJSON_AddNumberToObject(root, "total", (double)total);
    cJSON *arr = cJSON_AddArrayToObject(root, "entries");
    for (size_t i = 0; i < n; ++i) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", ents[i].name);
        cJSON_AddNumberToObject(o, "size", ents[i].size);
        cJSON_AddBoolToObject(o, "dir", ents[i].is_dir);
        const uint8_t rule = ents[i].is_dir ? 0U : rlp_rule_get(ents[i].name);
        if (rule) cJSON_AddNumberToObject(o, "rule", rule);
        cJSON_AddItemToArray(arr, o);
    }
    free(ents);
    free(path);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    send_json(req, out ? out : "{\"ok\":false}", out ? 200 : 500);
    free(out);
    return ESP_OK;
}

/* All names on the card in one answer, for the search. Text, a line each: "/folder" (its files follow), "file".
 * The last line is "." or, if it was too much, "+". Without sizes: those need a search per file. */
#define INDEX_DEPTH 6U
#define INDEX_NAMES 6000U
#define INDEX_US    20000000LL

typedef struct {
    char   path[RLP_FM_PATH_MAX + 1U];
    char   out[1024];
    size_t used;
    struct { DIR *dir; uint16_t len; bool told; } at[INDEX_DEPTH];
} fs_index_t;

static bool index_put(httpd_req_t *req, fs_index_t *x, const char *text) {
    const size_t n = strlen(text);
    if (x->used + n + 1U > sizeof(x->out)) {
        if (httpd_resp_send_chunk(req, x->out, (ssize_t)x->used) != ESP_OK) return false;
        x->used = 0;
    }
    memcpy(x->out + x->used, text, n);
    x->used += n;
    x->out[x->used++] = '\n';
    return true;
}

static esp_err_t h_fs_index(httpd_req_t *req) {
    if (!require_auth(req, false)) return ESP_OK;
    if (!rlp_storage_sd_available()) { send_json(req, "{\"ok\":false,\"msg\":\"No SD card\"}", 404); return ESP_OK; }
    fs_index_t *x = (fs_index_t *)calloc(1, sizeof(*x));
    if (!x) { send_json(req, "{\"ok\":false,\"msg\":\"OOM\"}", 500); return ESP_OK; }
    strcpy(x->path, "/sdcard");
    x->at[0].len = (uint16_t)strlen(x->path);
    x->at[0].dir = opendir(x->path);
    if (!x->at[0].dir) {
        free(x);
        send_json(req, "{\"ok\":false,\"msg\":\"Cannot read the card\"}", 500);
        return ESP_OK;
    }
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const int64_t end = esp_timer_get_time() + INDEX_US;
    uint32_t names = 0;
    size_t deep = 1;
    bool ok = true, all = true;
    while (deep > 0U && ok) {
        const size_t d = deep - 1U, len = x->at[d].len;
        const struct dirent *e = readdir(x->at[d].dir);
        x->path[len] = '\0';
        if (!e || names >= INDEX_NAMES || esp_timer_get_time() > end) {
            if (e) all = false;
            closedir(x->at[d].dir);
            deep--;
            if (deep > 0U) x->at[deep - 1U].told = false; /* Its next file needs the folder's name again */
            continue;
        }
        names++;
        const size_t n = strlen(e->d_name);
        if (!rlp_fml_name_ok(e->d_name) || len + 1U + n > RLP_FM_PATH_MAX) continue;
        if (e->d_type == DT_DIR) {
            if (e->d_name[0] == '.' || strcmp(e->d_name, "System Volume Information") == 0) continue;
            if (deep == INDEX_DEPTH) { all = false; continue; }
            x->path[len] = '/';
            memcpy(x->path + len + 1U, e->d_name, n + 1U);
            DIR *sub = opendir(x->path);
            if (!sub) continue;
            x->at[deep].dir = sub;
            x->at[deep].len = (uint16_t)(len + 1U + n);
            x->at[deep].told = false;
            deep++;
            continue;
        }
        if (!x->at[d].told) ok = index_put(req, x, x->path);
        x->at[d].told = true;
        ok = ok && index_put(req, x, e->d_name);
    }
    while (deep > 0U) closedir(x->at[--deep].dir);
    ok = ok && index_put(req, x, all ? "." : "+");
    ok = ok && httpd_resp_send_chunk(req, x->out, (ssize_t)x->used) == ESP_OK && httpd_resp_send_chunk(req, NULL, 0) == ESP_OK;
    free(x);
    return ok ? ESP_OK : ESP_FAIL;
}

static esp_err_t h_fs_get(httpd_req_t *req) {
    if (!require_auth(req, false)) return ESP_OK;
    char *path = (char *)malloc(RLP_FM_PATH_MAX + 1U);
    if (!path) { send_json(req, "{\"ok\":false,\"msg\":\"OOM\"}", 500); return ESP_OK; }
    if (!get_query_param(req, "path", path, RLP_FM_PATH_MAX + 1U) ||
        !rlp_fm_path_ok(path) || strcmp(path, "/sdcard") == 0) {
        free(path);
        send_json(req, "{\"ok\":false,\"msg\":\"Invalid path\"}", 400);
        return ESP_OK;
    }
    if (!rlp_storage_sd_available()) {
        free(path);
        send_json(req, "{\"ok\":false,\"msg\":\"No SD card\"}", 404);
        return ESP_OK;
    }
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        free(path);
        send_json(req, "{\"ok\":false,\"msg\":\"Not found\"}", 404);
        return ESP_OK;
    }
    FILE *f = rlp_open_fast(path);
    char *buf = (char *)malloc(RLP_WEB_FS_CHUNK);
    if (!f || !buf) {
        if (f) fclose(f);
        free(buf);
        free(path);
        send_json(req, "{\"ok\":false,\"msg\":\"Read error\"}", 500);
        return ESP_OK;
    }
    const char *base = rlp_fml_basename(path);
    char safe_base[RLP_FM_NAME_MAX + 1U];
    size_t w = 0;
    for (size_t i = 0; base[i] && w + 1 < sizeof(safe_base); ++i) {
        char c = base[i];
        safe_base[w++] = (isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-') ? c : '_';
    }
    safe_base[w] = '\0';
    char cd[140];
    snprintf(cd, sizeof(cd), "attachment; filename=\"%s\"", safe_base[0] ? safe_base : "file.bin");
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Content-Disposition", cd);
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    esp_err_t err = ESP_OK;
    size_t r;
    while ((r = fread(buf, 1, RLP_WEB_FS_CHUNK, f)) > 0) {
        err = httpd_resp_send_chunk(req, buf, (ssize_t)r);
        if (err != ESP_OK) break;
    }
    if (err == ESP_OK) httpd_resp_send_chunk(req, NULL, 0);
    fclose(f);
    free(buf);
    free(path);
    return err;
}

/* A refusal while the browser still sends would look like a broken connection there. So the page asks first,
 * with ?check=SIZE and no content, and only sends the file after a yes. */
static bool is_check(httpd_req_t *req, size_t *size) {
    char n[16];
    *size = req->content_len;
    if (req->content_len != 0 || !get_query_param(req, "check", n, sizeof(n))) return false;
    *size = (size_t)strtoul(n, NULL, 10);
    return true;
}

/* Something changed since the check: takes what still comes for a moment, so that the answer gets through. */
static esp_err_t refuse_after(httpd_req_t *req, const char *json, int code, uint32_t wait_s) {
    httpd_resp_set_hdr(req, "Connection", "close");
    send_json(req, json, code);
    char *buf = req->content_len > 0 ? (char *)malloc(1024) : NULL;
    const int64_t end = esp_timer_get_time() + wait_s * 1000000LL;
    while (buf && esp_timer_get_time() < end && httpd_req_recv(req, buf, 1024) > 0) {}
    free(buf);
    return ESP_FAIL;
}

static esp_err_t refuse_upload(httpd_req_t *req, const char *json, int code) { return refuse_after(req, json, code, 3U); }

static esp_err_t h_fs_put(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    size_t size;
    const bool check = is_check(req, &size);
    char *path = (char *)malloc(RLP_FM_PATH_MAX + 1U);
    char *tmp = (char *)malloc(RLP_FM_PATH_MAX + 6U);
    if (!path || !tmp) {
        free(path); free(tmp);
        return refuse_upload(req, "{\"ok\":false,\"msg\":\"Not enough memory. Try again\"}", 500);
    }
    if (!get_query_param(req, "path", path, RLP_FM_PATH_MAX + 1U) ||
        !rlp_fm_path_ok(path) || strcmp(path, "/sdcard") == 0 ||
        size > RLP_WEB_UPLOAD_MAX) {
        free(path); free(tmp);
        return refuse_upload(req, "{\"ok\":false,\"msg\":\"Name not possible, or larger than 64 MB\"}", 400);
    }
    if (!rlp_storage_sd_available()) {
        free(path); free(tmp);
        return refuse_upload(req, "{\"ok\":false,\"msg\":\"No SD card\"}", 404);
    }
    char only_new[4];
    struct stat there;
    if (get_query_param(req, "new", only_new, sizeof(only_new)) && only_new[0] == '1' && stat(path, &there) == 0) {
        free(path); free(tmp);
        return refuse_upload(req, "{\"ok\":false,\"msg\":\"A file with this name is there already\"}", 409);
    }
    uint64_t tb = 0, fb = 0;
    if (esp_vfs_fat_info("/sdcard", &tb, &fb) == ESP_OK && size > fb) {
        free(path); free(tmp);
        return refuse_upload(req, "{\"ok\":false,\"msg\":\"Not enough space on the SD card\"}", 400);
    }
    if (!rlp_launcher_bkp_yield() || !rlp_update_claim_op(RLP_FLASH_OP_SD_CARD)) {
        free(path); free(tmp);
        return refuse_upload(req, "{\"ok\":false,\"msg\":\"Another job is running. Wait for it\"}", 409);
    }
    if (check) {
        rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
        free(path); free(tmp);
        send_json(req, "{\"ok\":true}", 200);
        return ESP_OK;
    }
    snprintf(tmp, RLP_FM_PATH_MAX + 6U, "%s.part", path);
    FILE *f = fopen(tmp, "wb");
    char *buf = (char *)malloc(RLP_WEB_FS_CHUNK);
    if (!f || !buf) {
        if (f) { fclose(f); unlink(tmp); }
        free(buf); free(path); free(tmp);
        rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
        return refuse_upload(req, "{\"ok\":false,\"msg\":\"The card does not take this file\"}", 500);
    }
    setvbuf(f, NULL, _IOFBF, RLP_FAST_FILE_BUF); /* The network brings pieces of any size */
    size_t left = req->content_len;
    int idle = 0;
    bool ok = true;
    while (left > 0) {
        int r = httpd_req_recv(req, buf, left < RLP_WEB_FS_CHUNK ? left : RLP_WEB_FS_CHUNK);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++idle < 3) continue;
        if (r <= 0 || fwrite(buf, 1, (size_t)r, f) != (size_t)r) { ok = false; break; }
        idle = 0;
        left -= (size_t)r;
    }
    free(buf);
    if (ok) ok = (fflush(f) == 0);
    if (fclose(f) != 0) ok = false;
    if (ok && left == 0) {
        unlink(path);
        ok = (rename(tmp, path) == 0);
    } else {
        ok = false;
    }
    if (!ok) unlink(tmp);
    rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
    free(path);
    free(tmp);
    if (!ok) return refuse_upload(req, "{\"ok\":false,\"msg\":\"Cannot write to the SD card\"}", 500);
    send_json(req, "{\"ok\":true,\"msg\":\"Uploaded\"}", 200);
    return ESP_OK;
}

static esp_err_t h_fs_save(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    char *path = (char *)malloc(RLP_FM_PATH_MAX + 1U);
    if (!path) { send_json(req, "{\"ok\":false,\"msg\":\"OOM\"}", 500); return ESP_OK; }
    if (!get_query_param(req, "path", path, RLP_FM_PATH_MAX + 1U) ||
        !rlp_fm_path_ok(path) || strcmp(path, "/sdcard") == 0 ||
        req->content_len > RLP_WEB_SAVE_MAX) {
        free(path);
        send_json(req, "{\"ok\":false,\"msg\":\"Bad path or >32 KB\"}", 400);
        return ESP_OK;
    }
    char *data = (req->content_len > 0) ? read_body(req, RLP_WEB_SAVE_MAX, NULL) : NULL;
    if (req->content_len > 0 && !data) {
        free(path);
        send_json(req, "{\"ok\":false,\"msg\":\"Read failed\"}", 400);
        return ESP_OK;
    }
    if (!rlp_storage_sd_available()) {
        free(data); free(path);
        send_json(req, "{\"ok\":false,\"msg\":\"No SD card\"}", 404);
        return ESP_OK;
    }
    char *tmp = (char *)malloc(RLP_FM_PATH_MAX + 6U);
    if (!tmp) { free(data); free(path); send_json(req, "{\"ok\":false,\"msg\":\"OOM\"}", 500); return ESP_OK; }
    if (!rlp_launcher_bkp_yield() || !rlp_update_claim_op(RLP_FLASH_OP_SD_CARD)) {
        free(tmp); free(data); free(path);
        send_json(req, "{\"ok\":false,\"msg\":\"Busy\"}", 400);
        return ESP_OK;
    }
    snprintf(tmp, RLP_FM_PATH_MAX + 6U, "%s.part", path);
    FILE *f = fopen(tmp, "wb");
    bool ok = false;
    if (f) {
        ok = (req->content_len == 0 || fwrite(data, 1, req->content_len, f) == req->content_len);
        ok = (fflush(f) == 0) && ok;
        ok = (fclose(f) == 0) && ok;
        if (ok) { unlink(path); ok = (rename(tmp, path) == 0); }
        if (!ok) unlink(tmp);
    }
    rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
    free(tmp);
    free(data);
    free(path);
    send_json(req, ok ? "{\"ok\":true,\"msg\":\"Saved\"}" : "{\"ok\":false,\"msg\":\"Save failed\"}",
              ok ? 200 : 500);
    return ESP_OK;
}

static esp_err_t h_fs_op(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    char *body = read_body(req, 768, NULL);
    if (!body) { send_json(req, "{\"ok\":false,\"msg\":\"Bad request\"}", 400); return ESP_OK; }
    cJSON *root = cJSON_Parse(body);
    free(body);
    cJSON *jop = root ? cJSON_GetObjectItem(root, "op") : NULL;
    cJSON *jp = root ? cJSON_GetObjectItem(root, "path") : NULL;
    cJSON *jt = root ? cJSON_GetObjectItem(root, "to") : NULL;
    const char *op = cJSON_IsString(jop) ? jop->valuestring : "";
    const char *p = cJSON_IsString(jp) ? jp->valuestring : "";
    const char *to = cJSON_IsString(jt) ? jt->valuestring : "";

    esp_err_t err = ESP_ERR_INVALID_ARG;
    const char *msg = "Bad op";
    if (strcmp(op, "mkdir") == 0) {
        err = rlp_fm_mkdir(p);
        msg = (err == ESP_OK) ? "Folder created" : "Create failed";
    } else if (strcmp(op, "rename") == 0) {
        err = rlp_fm_rename(p, to);
        msg = (err == ESP_OK) ? "Renamed" : "Rename failed";
    } else if (strcmp(op, "rule") == 0) { /* Pin and radios of one app, see app_rules_logic.h */
        const cJSON *v = cJSON_GetObjectItem(root, "rule");
        if (cJSON_IsNumber(v) && v->valueint >= 0 && v->valueint <= (int)RLP_RULE_FLAGS && rlp_fm_path_ok(p)) {
            err = rlp_rule_set(strrchr(p, '/') ? strrchr(p, '/') + 1 : p, (uint8_t)v->valueint);
        }
        msg = err == ESP_OK ? "Saved" : err == ESP_ERR_NO_MEM ? "Too many blocked apps" : "Could not save";
    } else if (strcmp(op, "copy") == 0) {
        err = rlp_fm_start_copy(p, to, false);
        msg = (err == ESP_OK) ? "Copying..." : "Copy failed";
    } else if (strcmp(op, "move") == 0) {
        err = rlp_fm_start_copy(p, to, true);
        msg = (err == ESP_OK) ? "Moving..." : "Move failed";
    } else if (strcmp(op, "delete") == 0) {
        err = rlp_fm_start_delete(p);
        msg = (err == ESP_OK) ? "Deleting..." : "Delete failed";
    } else if (strcmp(op, "encrypt") == 0 || strcmp(op, "decrypt") == 0) {
        const bool seal = op[0] == 'e';
        err = !rlp_vault_on() ? ESP_ERR_NOT_ALLOWED : seal ? rlp_fm_start_seal(p) : rlp_fm_start_unseal(p);
        msg = err == ESP_OK                ? (seal ? "Encrypting..." : "Decrypting...")
            : err == ESP_ERR_NOT_ALLOWED   ? "Turn on the secrets vault at the board first"
            : err == ESP_ERR_NOT_FOUND     ? "Open Secrets vault > Key for files at the board first"
            : err == ESP_ERR_INVALID_SIZE  ? "Name too long"
            : err == ESP_ERR_INVALID_STATE ? "Wait for the current job" : "Could not start";
    }
    if (root) cJSON_Delete(root);
    char resp[96];
    snprintf(resp, sizeof(resp), "{\"ok\":%s,\"msg\":\"%s\"}", err == ESP_OK ? "true" : "false", msg);
    send_json(req, resp, err == ESP_OK ? 200 : 400);
    return ESP_OK;
}

/* ---- App installer endpoints ---- */

static esp_err_t h_app_push(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    size_t size;
    const bool check = is_check(req, &size);
    if (!rlp_sec_get_allow_unsigned_apps()) {
        return refuse_upload(req, "{\"ok\":false,\"msg\":\"Turn on Unsigned apps at the board\"}", 403);
    }
    char name[RLP_INST_NAME_MAX + 1U] = {0};
    char fl_s[16] = {0};
    get_query_param(req, "name", name, sizeof(name));
    uint8_t flags = get_query_param(req, "flags", fl_s, sizeof(fl_s))
                  ? (uint8_t)(strtoul(fl_s, NULL, 10) & 0x03U) : 0;
    if (size == 0 || size > RLP_WEB_APP_MAX) {
        return refuse_upload(req, "{\"ok\":false,\"msg\":\"Bad file size (max 16 MB)\"}", 400);
    }
    if (check) {
        const bool busy = rlp_inst_is_busy() || rlp_update_get_active_op() != RLP_FLASH_OP_NONE;
        send_json(req, busy ? "{\"ok\":false,\"msg\":\"Another job is running. Wait for it\"}" : "{\"ok\":true}", busy ? 409 : 200);
        return ESP_OK;
    }
    esp_err_t err = rlp_inst_push_begin(name[0] ? name : "upload.bin", (uint32_t)req->content_len, flags);
    if (err != ESP_OK) {
        return refuse_upload(req, "{\"ok\":false,\"msg\":\"Installer busy or not ready\"}", 400);
    }
    char *buf = (char *)malloc(RLP_WEB_FS_CHUNK);
    size_t left = req->content_len;
    int idle = 0;
    while (buf && left > 0) {
        int r = httpd_req_recv(req, buf, left < RLP_WEB_FS_CHUNK ? left : RLP_WEB_FS_CHUNK);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++idle < 3) continue;
        if (r <= 0 || rlp_inst_push(buf, (size_t)r) != ESP_OK) break;
        idle = 0;
        left -= (size_t)r;
    }
    free(buf);
    err = rlp_inst_push_end(left == 0);
    rlp_inst_status_t st;
    rlp_inst_get_status(&st);
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", err == ESP_OK);
    cJSON_AddStringToObject(root, "msg", st.msg[0] ? st.msg : (err == ESP_OK ? "Installed" : "Failed"));
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    /* An app that turned out not to fit: the browser reads why only when it has sent everything. */
    if (left > 0) refuse_after(req, out ? out : "{\"ok\":false}", 400, 40U);
    else send_json(req, out ? out : "{\"ok\":false}", err == ESP_OK ? 200 : 400);
    free(out);
    if (err == ESP_OK && (flags & RLP_INST_F_START)) {
        vTaskDelay(pdMS_TO_TICKS(500)); /* The browser gets its answer first */
        rlp_update_start_other_slot();
    }
    return left == 0 ? ESP_OK : ESP_FAIL;
}

static const char *json_str(const cJSON *root, const char *key) {
    const cJSON *j = root ? cJSON_GetObjectItem(root, key) : NULL;
    return cJSON_IsString(j) ? j->valuestring : "";
}

static esp_err_t h_app_url(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    char *body = read_body(req, 768, NULL);
    if (!body) { send_json(req, "{\"ok\":false,\"msg\":\"Bad request\"}", 400); return ESP_OK; }
    cJSON *root = cJSON_Parse(body);
    free(body);
    cJSON *ju = root ? cJSON_GetObjectItem(root, "url") : NULL;
    cJSON *jn = root ? cJSON_GetObjectItem(root, "name") : NULL;
    cJSON *jf = root ? cJSON_GetObjectItem(root, "flags") : NULL;
    const char *url = cJSON_IsString(ju) ? ju->valuestring : "";
    const char *name = cJSON_IsString(jn) ? jn->valuestring : "app";
    uint8_t flags = cJSON_IsNumber(jf) ? (uint8_t)((int)jf->valuedouble & 0x07) : 0;

    const char *file = json_str(root, "file"); /* Not an app: only to the card */
    if (file[0]) {
        const esp_err_t fe = rlp_dl_add_other(url, file);
        if (fe == ESP_OK) rlp_dl_hold();
        cJSON_Delete(root);
        send_json(req, fe == ESP_OK ? "{\"ok\":true,\"msg\":\"Added. Starts in 10 s\"}"
                     : fe == ESP_ERR_INVALID_ARG ? "{\"ok\":false,\"msg\":\"This address or file type is not possible\"}"
                     : fe == ESP_ERR_NOT_FOUND ? "{\"ok\":false,\"msg\":\"No SD card\"}"
                     : fe == ESP_ERR_NO_MEM ? "{\"ok\":false,\"msg\":\"The download list is full\"}"
                                            : "{\"ok\":false,\"msg\":\"Already on its way\"}",
                  fe == ESP_OK ? 200 : 400);
        return ESP_OK;
    }

    if (!(flags & RLP_INST_F_SAVE_SD) && !rlp_sec_get_allow_unsigned_apps()) {
        if (root) cJSON_Delete(root);
        send_json(req, "{\"ok\":false,\"msg\":\"Turn on Unsigned apps at the board\"}", 403);
        return ESP_OK;
    }
    rlp_inst_origin_t from;
    snprintf(from.fid, sizeof(from.fid), "%.39s", json_str(root, "fid"));
    snprintf(from.version, sizeof(from.version), "%.23s", json_str(root, "version"));
    snprintf(from.date, sizeof(from.date), "%.10s", json_str(root, "date"));
    esp_err_t err = rlp_inst_start_listed(url, name, flags, from.fid[0] ? &from : NULL);
    if (err == ESP_OK && (flags & RLP_INST_F_SAVE_SD)) rlp_dl_hold();
    if (root) cJSON_Delete(root);
    const char *msg = (err == ESP_OK) ? (flags & RLP_INST_F_SAVE_SD) ? "Added. Starts in 10 s"
                                    : "Started. This page is offline until the download ends"
                    : (err == ESP_ERR_INVALID_ARG) ? "Need https:// URL"
                    : (err == ESP_ERR_NOT_FOUND) ? "No SD card"
                    : (err == ESP_ERR_NOT_ALLOWED) ? "Unsigned apps disabled"
                    : (err == ESP_ERR_NO_MEM && (flags & RLP_INST_F_SAVE_SD)) ? "The download list is full"
                    : "Busy, or already on its way";
    char resp[112];
    snprintf(resp, sizeof(resp), "{\"ok\":%s,\"msg\":\"%s\"}", err == ESP_OK ? "true" : "false", msg);
    send_json(req, resp, err == ESP_OK ? 200 : 400);
    return ESP_OK;
}

static esp_err_t h_app_status(httpd_req_t *req) {
    if (!require_auth(req, false)) return ESP_OK;
    rlp_inst_status_t st; rlp_inst_get_status(&st);
    rlp_data_status_t ds; rlp_data_get_status(&ds);
    rlp_fm_status_t fs; rlp_fm_get_status(&fs);
    char app_name[RLP_INST_NAME_MAX + 1U] = {0};
    rlp_inst_app_name(app_name, sizeof(app_name));

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "busy", st.busy);
    cJSON_AddBoolToObject(root, "doneOk", st.done_ok);
    cJSON_AddNumberToObject(root, "pct", st.pct);
    cJSON_AddNumberToObject(root, "doneKb", st.done_kb);
    cJSON_AddNumberToObject(root, "totalKb", st.total_kb);
    cJSON_AddStringToObject(root, "name", st.name);
    cJSON_AddStringToObject(root, "msg", st.msg);
    cJSON_AddStringToObject(root, "appName", app_name);
    char net_key[NET_KEY_LEN + 1U];
    if (app_name[0] != '\0' && rlp_net_installed_key(net_key)) {
        cJSON_AddStringToObject(root, "net", net_key);
        cJSON_AddNumberToObject(root, "netPort", RLP_NET_PORT);
    }
    cJSON_AddBoolToObject(root, "mon", app_name[0] != '\0' && rlp_inst_app_has_monitor());
    cJSON_AddBoolToObject(root, "swap", RLP_BOARD_TUNED);
    rlp_inst_origin_t from;
    memset(&from, 0, sizeof(from));
    if (rlp_inst_app_origin(&from)) {
        cJSON_AddStringToObject(root, "fid", from.fid);
        cJSON_AddStringToObject(root, "version", from.version);
        cJSON_AddStringToObject(root, "date", from.date);
    }
    rlp_space_plan_t plan;
    rlp_space_current(&plan);
    cJSON_AddBoolToObject(root, "hasData", plan.count > 0U || plan.own_nvs);
    cJSON_AddBoolToObject(root, "resetStay", rlp_update_get_reset_mode() == RLP_RESET_STAY);
    cJSON_AddBoolToObject(root, "saved", rlp_data_has_backup());
    cJSON_AddBoolToObject(root, "sd", rlp_storage_sd_available());
    cJSON_AddNumberToObject(root, "space", rlp_wide_max_bytes());
    cJSON_AddBoolToObject(root, "large", plan.wide);
    cJSON_AddBoolToObject(root, "allowUnsigned", rlp_sec_get_allow_unsigned_apps());
    rlp_dl_item_t *dl = malloc(sizeof(*dl) * RLP_DL_MAX);
    const size_t dl_n = dl ? rlp_dl_list(dl, RLP_DL_MAX) : 0U;
    cJSON_AddNumberToObject(root, "upd", rlp_upd_count());
    char upd_names[160];
    if (rlp_upd_names(upd_names, sizeof(upd_names))) cJSON_AddStringToObject(root, "updNames", upd_names);
    cJSON *da = cJSON_AddArrayToObject(root, "dl");
    for (size_t i = 0; i < dl_n; ++i) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", dl[i].id);
        cJSON_AddNumberToObject(o, "state", dl[i].state);
        cJSON_AddNumberToObject(o, "pct", dl[i].pct);
        cJSON_AddStringToObject(o, "name", dl[i].name);
        cJSON_AddStringToObject(o, "msg", dl[i].msg);
        cJSON_AddItemToArray(da, o);
    }
    free(dl);
    cJSON *d = cJSON_AddObjectToObject(root, "data");
    cJSON_AddBoolToObject(d, "busy", ds.busy);
    cJSON_AddNumberToObject(d, "pct", ds.pct);
    cJSON_AddStringToObject(d, "msg", ds.msg);
    cJSON *f = cJSON_AddObjectToObject(root, "fm");
    cJSON_AddBoolToObject(f, "busy", fs.busy);
    cJSON_AddNumberToObject(f, "pct", fs.pct);
    cJSON_AddStringToObject(f, "msg", fs.msg);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    send_json(req, out ? out : "{}", out ? 200 : 500);
    free(out);
    return ESP_OK;
}

static esp_err_t h_app_action(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    char *body = read_body(req, 128, NULL);
    if (!body) { send_json(req, "{\"ok\":false}", 400); return ESP_OK; }
    cJSON *root = cJSON_Parse(body);
    free(body);
    cJSON *ja = root ? cJSON_GetObjectItem(root, "action") : NULL;
    const char *a = cJSON_IsString(ja) ? ja->valuestring : "";
    if (!a[0] && root) {
        if (cJSON_GetObjectItem(root, "start")) a = "start";
        else if (cJSON_GetObjectItem(root, "remove")) a = "remove";
        else if (cJSON_GetObjectItem(root, "cancel")) a = "cancel";
    }
    esp_err_t err = ESP_ERR_INVALID_ARG;
    const char *msg = "Unknown action";
    if (strcmp(a, "cancel") == 0) {
        rlp_inst_cancel();
        err = ESP_OK;
        msg = "Cancelling...";
    } else if (strcmp(a, "upd_all") == 0) {
        const uint8_t n = rlp_upd_download(NULL);
        err = n > 0U ? ESP_OK : ESP_FAIL;
        msg = n > 0U ? "Added to the downloads" : "The download list is full";
        rlp_dl_hold();
    } else if (strcmp(a, "dl_cancel") == 0 || strcmp(a, "dl_retry") == 0) {
        const cJSON *ji = cJSON_GetObjectItem(root, "id");
        const uint16_t id = cJSON_IsNumber(ji) ? (uint16_t)ji->valuedouble : 0U;
        err = ESP_OK;
        if (a[3] == 'c') rlp_dl_cancel(id);
        else err = rlp_dl_retry(id);
        msg = (err == ESP_OK) ? "Done" : "Not in the list";
    } else if (strcmp(a, "remove") == 0) {
        err = rlp_inst_remove_app();
        msg = (err == ESP_OK) ? "Removed" : "Busy or failed";
    } else if (strcmp(a, "data_save") == 0) {
        err = rlp_data_start_backup();
        msg = (err == ESP_OK) ? "Saving data..." : err == ESP_ERR_NOT_FOUND ? "No SD card" : "Busy or failed";
    } else if (strcmp(a, "data_restore") == 0) {
        err = rlp_data_start_restore();
        msg = (err == ESP_OK) ? "Restoring data..." : err == ESP_ERR_NOT_FOUND ? "No SD card" : "Busy or failed";
    } else if (strcmp(a, "data_clear") == 0) {
        err = rlp_data_start_clear();
        msg = (err == ESP_OK) ? "Clearing data..." : "Busy or failed";
    } else if (strcmp(a, "start") == 0) {
        const rlp_ota_status_t *ota = rlp_update_get_status();
        if (ota->alt_img_valid && ota->return_supported && !rlp_inst_is_busy()) {
            cJSON_Delete(root);
            send_json(req, "{\"ok\":true,\"msg\":\"Starting...\"}", 200);
            session_keep(find_valid_session(req, true)); /* The way back needs no new PIN */
            vTaskDelay(pdMS_TO_TICKS(500));
            rlp_update_start_other_slot();
            return ESP_OK;
        }
        err = !ota->return_supported ? ESP_ERR_NOT_SUPPORTED : ESP_ERR_INVALID_STATE;
        msg = (err == ESP_OK) ? "Starting..."
            : (err == ESP_ERR_NOT_SUPPORTED) ? "Needs USB bootloader update"
            : "Cannot start app";
    }
    if (root) cJSON_Delete(root);
    char resp[96];
    snprintf(resp, sizeof(resp), "{\"ok\":%s,\"msg\":\"%s\"}", err == ESP_OK ? "true" : "false", msg);
    send_json(req, resp, err == ESP_OK ? 200 : 400);
    return ESP_OK;
}

/* ---- NVS editor (never exposes or modifies rlp_*, seer_*, nvs.net80211) ---- */

static const char *nvs_type_str(nvs_type_t t) {
    switch (t) {
        case NVS_TYPE_U8:   return "u8";
        case NVS_TYPE_I8:   return "i8";
        case NVS_TYPE_U16:  return "u16";
        case NVS_TYPE_I16:  return "i16";
        case NVS_TYPE_U32:  return "u32";
        case NVS_TYPE_I32:  return "i32";
        case NVS_TYPE_U64:  return "u64";
        case NVS_TYPE_I64:  return "i64";
        case NVS_TYPE_STR:  return "str";
        case NVS_TYPE_BLOB: return "blob";
        default:            return "other";
    }
}

/* The installed app's own settings partition, or with "shared" (or for a large app) the
 * launcher's, where apps of older versions left their settings. */
static const char *nvs_area_open(bool shared) {
    return !shared && rlp_space_nvs_open() ? RLP_SPACE_APP_NVS : NVS_DEFAULT_PART_NAME;
}

static bool nvs_area_busy(httpd_req_t *req) {
    rlp_data_status_t ds;
    rlp_data_get_status(&ds);
    if (!ds.busy && !rlp_inst_is_busy()) return false;
    send_json(req, "{\"ok\":false,\"msg\":\"Wait for the current job\"}", 409);
    return true;
}

static void nvs_area_close(const char *part) {
    if (strcmp(part, RLP_SPACE_APP_NVS) == 0) rlp_space_nvs_close();
}

/* The names of the launcher's areas mean nothing special inside the app's own partition. */
static bool nvs_blocked_in(const char *part, const char *ns) {
    return !ns || !ns[0] || (strcmp(part, NVS_DEFAULT_PART_NAME) == 0 && is_nvs_ns_blocked(ns));
}

/* The small printf cannot print 64-bit numbers (CONFIG_NEWLIB_NANO_FORMAT). out: 22 bytes or more */
static void fmt_u64(char *out, uint64_t v, bool minus) {
    char d[20];
    size_t n = 0;
    do { d[n++] = (char)('0' + v % 10U); v /= 10U; } while (v);
    if (minus) *out++ = '-';
    while (n) *out++ = d[--n];
    *out = '\0';
}

static esp_err_t h_nvs_get(httpd_req_t *req) {
    if (!require_auth(req, false)) return ESP_OK;
    if (nvs_area_busy(req)) return ESP_OK;
    char sh[4] = {0};
    const char *part = nvs_area_open(get_query_param(req, "shared", sh, sizeof(sh)) && sh[0] == '1');
    char ns[32] = {0};
    bool has_ns = get_query_param(req, "ns", ns, sizeof(ns)) && ns[0] != '\0';

    cJSON *root = cJSON_CreateObject();
    if (!has_ns) {
        cJSON_AddBoolToObject(root, "ok", true);
        cJSON_AddBoolToObject(root, "own", strcmp(part, RLP_SPACE_APP_NVS) == 0);
        cJSON *arr = cJSON_AddArrayToObject(root, "namespaces");
        char (*seen)[16] = (char (*)[16])calloc(RLP_WEB_NVS_MAX_NS, 16);
        size_t n_seen = 0;
        nvs_iterator_t it = NULL;
        esp_err_t e = nvs_entry_find(part, NULL, NVS_TYPE_ANY, &it);
        while (seen && e == ESP_OK && it != NULL) {
            nvs_entry_info_t info;
            nvs_entry_info(it, &info);
            if (!nvs_blocked_in(part, info.namespace_name)) {
                bool dup = false;
                for (size_t i = 0; i < n_seen; ++i) {
                    if (strcmp(seen[i], info.namespace_name) == 0) { dup = true; break; }
                }
                if (!dup && n_seen < RLP_WEB_NVS_MAX_NS) {
                    snprintf(seen[n_seen++], 16, "%.15s", info.namespace_name);
                    cJSON_AddItemToArray(arr, cJSON_CreateString(info.namespace_name));
                }
            }
            e = nvs_entry_next(&it);
        }
        if (it) nvs_release_iterator(it);
        free(seen);
    } else if (nvs_blocked_in(part, ns)) {
        nvs_area_close(part);
        cJSON_Delete(root);
        send_json(req, "{\"ok\":false,\"msg\":\"Protected namespace\"}", 403);
        return ESP_OK;
    } else {
        cJSON_AddBoolToObject(root, "ok", true);
        cJSON_AddStringToObject(root, "ns", ns);
        cJSON *arr = cJSON_AddArrayToObject(root, "entries");
        nvs_handle_t h = 0;
        if (nvs_open_from_partition(part, ns, NVS_READONLY, &h) == ESP_OK) {
            nvs_iterator_t it = NULL;
            esp_err_t e = nvs_entry_find(part, ns, NVS_TYPE_ANY, &it);
            size_t cnt = 0;
            while (e == ESP_OK && it != NULL && cnt < RLP_WEB_NVS_MAX_KEYS) {
                nvs_entry_info_t info;
                nvs_entry_info(it, &info);
                cJSON *o = cJSON_CreateObject();
                cJSON_AddStringToObject(o, "key", info.key);
                cJSON_AddStringToObject(o, "type", nvs_type_str(info.type));
                char vbuf[128] = "";
                if (info.type == NVS_TYPE_U8) { uint8_t v = 0; nvs_get_u8(h, info.key, &v); snprintf(vbuf, sizeof(vbuf), "%u", (unsigned)v); }
                else if (info.type == NVS_TYPE_I8) { int8_t v = 0; nvs_get_i8(h, info.key, &v); snprintf(vbuf, sizeof(vbuf), "%d", (int)v); }
                else if (info.type == NVS_TYPE_U16) { uint16_t v = 0; nvs_get_u16(h, info.key, &v); snprintf(vbuf, sizeof(vbuf), "%u", (unsigned)v); }
                else if (info.type == NVS_TYPE_I16) { int16_t v = 0; nvs_get_i16(h, info.key, &v); snprintf(vbuf, sizeof(vbuf), "%d", (int)v); }
                else if (info.type == NVS_TYPE_U32) { uint32_t v = 0; nvs_get_u32(h, info.key, &v); snprintf(vbuf, sizeof(vbuf), "%" PRIu32, v); }
                else if (info.type == NVS_TYPE_I32) { int32_t v = 0; nvs_get_i32(h, info.key, &v); snprintf(vbuf, sizeof(vbuf), "%" PRId32, v); }
                else if (info.type == NVS_TYPE_U64) { uint64_t v = 0; nvs_get_u64(h, info.key, &v); fmt_u64(vbuf, v, false); }
                else if (info.type == NVS_TYPE_I64) { int64_t v = 0; nvs_get_i64(h, info.key, &v); fmt_u64(vbuf, v < 0 ? 0U - (uint64_t)v : (uint64_t)v, v < 0); }
                else if (info.type == NVS_TYPE_STR) { size_t sz = sizeof(vbuf); if (nvs_get_str(h, info.key, vbuf, &sz) != ESP_OK) snprintf(vbuf, sizeof(vbuf), "(long)"); }
                else if (info.type == NVS_TYPE_BLOB) { size_t sz = 0; nvs_get_blob(h, info.key, NULL, &sz); snprintf(vbuf, sizeof(vbuf), "(%u B blob)", (unsigned)sz); }
                cJSON_AddStringToObject(o, "value", vbuf);
                cJSON_AddItemToArray(arr, o);
                cnt++;
                e = nvs_entry_next(&it);
            }
            if (it) nvs_release_iterator(it);
            nvs_close(h);
        }
    }
    nvs_area_close(part);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    send_json(req, out ? out : "{\"ok\":false}", out ? 200 : 500);
    free(out);
    return ESP_OK;
}

static esp_err_t h_nvs_post(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    if (nvs_area_busy(req)) return ESP_OK;
    char *body = read_body(req, 512, NULL);
    if (!body) { send_json(req, "{\"ok\":false}", 400); return ESP_OK; }
    cJSON *root = cJSON_Parse(body);
    free(body);
    cJSON *jns = root ? cJSON_GetObjectItem(root, "ns") : NULL;
    cJSON *jk = root ? cJSON_GetObjectItem(root, "key") : NULL;
    cJSON *jop = root ? cJSON_GetObjectItem(root, "op") : NULL;
    cJSON *jt = root ? cJSON_GetObjectItem(root, "type") : NULL;
    cJSON *jv = root ? cJSON_GetObjectItem(root, "value") : NULL;
    const char *ns = cJSON_IsString(jns) ? jns->valuestring : "";
    const char *key = cJSON_IsString(jk) ? jk->valuestring : "";
    const char *op = cJSON_IsString(jop) ? jop->valuestring : "";
    const char *type = cJSON_IsString(jt) ? jt->valuestring : "str";
    const char *val = cJSON_IsString(jv) ? jv->valuestring : "";

    cJSON *jsh = root ? cJSON_GetObjectItem(root, "shared") : NULL;
    const bool shared = cJSON_IsTrue(jsh);

    if (shared && is_nvs_ns_blocked(ns)) {
        if (root) cJSON_Delete(root);
        send_json(req, "{\"ok\":false,\"msg\":\"Protected namespace\"}", 403);
        return ESP_OK;
    }
    if (!key[0] || strlen(key) > 15) {
        if (root) cJSON_Delete(root);
        send_json(req, "{\"ok\":false,\"msg\":\"Invalid key\"}", 400);
        return ESP_OK;
    }
    nvs_handle_t h = 0;
    const char *part = nvs_area_open(shared);
    esp_err_t err = nvs_blocked_in(part, ns) ? ESP_ERR_NOT_ALLOWED : nvs_open_from_partition(part, ns, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        if (strcmp(op, "del") == 0) {
            err = nvs_erase_key(h, key);
        } else if (strcmp(op, "set") == 0) {
            if (strcmp(type, "str") == 0) err = nvs_set_str(h, key, val);
            else if (strcmp(type, "u8") == 0) err = nvs_set_u8(h, key, (uint8_t)strtoul(val, NULL, 10));
            else if (strcmp(type, "i8") == 0) err = nvs_set_i8(h, key, (int8_t)strtol(val, NULL, 10));
            else if (strcmp(type, "u16") == 0) err = nvs_set_u16(h, key, (uint16_t)strtoul(val, NULL, 10));
            else if (strcmp(type, "i16") == 0) err = nvs_set_i16(h, key, (int16_t)strtol(val, NULL, 10));
            else if (strcmp(type, "u32") == 0) err = nvs_set_u32(h, key, (uint32_t)strtoul(val, NULL, 10));
            else if (strcmp(type, "i32") == 0) err = nvs_set_i32(h, key, (int32_t)strtol(val, NULL, 10));
            else err = ESP_ERR_INVALID_ARG;
        } else {
            err = ESP_ERR_INVALID_ARG;
        }
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    nvs_area_close(part);
    if (root) cJSON_Delete(root);
    send_json(req, err == ESP_OK ? "{\"ok\":true,\"msg\":\"Updated\"}" : "{\"ok\":false,\"msg\":\"NVS error\"}",
              err == ESP_OK ? 200 : 400);
    return ESP_OK;
}

/* ---- Live screen ---- */

#if !RLP_HEADLESS
#define LIVE_ANSWER_US 600000LL /* Then the next request goes on: input waits for the end of this one */

/* 8 bytes: state, mode, width, height (both uint16), 2 unused. Then the bands, see live_view.h. */
static esp_err_t h_screen(httpd_req_t *req) {
    if (!require_auth(req, false)) return ESP_OK;
    const uint32_t mode = rlp_pref_get(RLP_PREF_LIVE);
    if (mode == RLP_LIVE_OFF) {
        send_json(req, "{\"ok\":false,\"msg\":\"Off. Turn it on at the board: Settings > Connection > Live screen\"}", 403);
        return ESP_OK;
    }
    char q[16] = {0};
    const bool all = httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK && strstr(q, "all=1") != NULL;
    const int64_t end = esp_timer_get_time() + LIVE_ANSWER_US;
    uint16_t w = 0, h = 0;
    const rlp_live_state_t st = rlp_live_open(all, &w, &h);
    const size_t cap = rlp_live_band_max(w);
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) { send_json(req, "{\"ok\":false,\"msg\":\"Low memory\"}", 500); return ESP_OK; }

    const uint8_t head[8] = { (uint8_t)st, (uint8_t)mode, (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8) };
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    esp_err_t err = httpd_resp_send_chunk(req, (const char *)head, sizeof(head));
    while (err == ESP_OK && st == RLP_LIVE_ON && esp_timer_get_time() < end) {
        const size_t n = rlp_live_next_band(buf, cap);
        if (n == 0U) break;
        err = httpd_resp_send_chunk(req, (const char *)buf, (ssize_t)n);
    }
    free(buf);
    if (err == ESP_OK) err = httpd_resp_send_chunk(req, NULL, 0);
    return err;
}

/* {"e":[[1,x,y] pressed or moved, [0,x,y] released, [2,key]]} */
static esp_err_t h_input(httpd_req_t *req) {
    if (!require_auth(req, true)) return ESP_OK;
    if (rlp_pref_get(RLP_PREF_LIVE) != RLP_LIVE_CONTROL) {
        send_json(req, "{\"ok\":false,\"msg\":\"View only\"}", 403);
        return ESP_OK;
    }
    char *body = read_body(req, 768, NULL);
    cJSON *root = body ? cJSON_Parse(body) : NULL;
    free(body);
    const cJSON *list = root ? cJSON_GetObjectItem(root, "e") : NULL;
    const cJSON *ev;
    cJSON_ArrayForEach(ev, list) {
        const cJSON *t = cJSON_GetArrayItem(ev, 0), *a = cJSON_GetArrayItem(ev, 1), *b = cJSON_GetArrayItem(ev, 2);
        if (!cJSON_IsNumber(t) || !cJSON_IsNumber(a)) continue;
        if (t->valueint == 2) rlp_live_send_key(a->valueint);
        else if (cJSON_IsNumber(b)) rlp_live_send_pointer(t->valueint == 1, a->valueint, b->valueint);
    }
    const bool ok = cJSON_IsArray(list);
    if (root) cJSON_Delete(root);
    send_json(req, ok ? "{\"ok\":true}" : "{\"ok\":false}", ok ? 200 : 400);
    return ESP_OK;
}

#endif

/* ---- Server lifecycle ---- */

static esp_err_t h_redir(httpd_req_t *req) {
    rlp_net_status_t ns;
    rlp_net_get_status(&ns);
    char ip[16] = {0};
    if (ns.connected && ns.ip[0]) memcpy(ip, ns.ip, sizeof(ip));
    else rlp_net_hotspot_info(NULL, NULL, ip);
    if (!ip[0]) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        httpd_resp_set_hdr(req, "Connection", "close");
        return httpd_resp_send(req, NULL, 0);
    }
    char loc[40];
    snprintf(loc, sizeof(loc), "https://%s/", ip);
    httpd_resp_set_status(req, "301 Moved Permanently");
    httpd_resp_set_hdr(req, "Location", loc);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    return httpd_resp_send(req, NULL, 0);
}

static bool              s_door, s_door_open; /* Wanted, and what the server at port 80 was started with */

static esp_err_t h_one(httpd_req_t *req) {
    xSemaphoreTake(s_one, portMAX_DELAY);
    const esp_err_t err = ((esp_err_t (*)(httpd_req_t *))req->user_ctx)(req);
    xSemaphoreGive(s_one);
    return err;
}

/* An answer goes out in pieces. Without this the last one waits up to 250 ms for the receipt of the one before. */
static void no_delay(int fd) {
    const int on = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
}

/* For the relay: esp_http_server sends each header as four pieces of a few bytes. They overflow the queue of the
 * receiver when it is busy with TLS, and what is lost comes again after more than a second. So they are collected. */
typedef struct {
    int    fd;
    size_t n;
    char   b[700];
} hold_t;
static hold_t *s_hold; /* Of the request that runs, under s_one */

static bool door_out(int fd, const char *p, size_t n) {
    while (n > 0U) {
        const int m = send(fd, p, n, 0);
        if (m <= 0) return false;
        p += m;
        n -= (size_t)m;
    }
    return true;
}

static bool door_flush(hold_t *h) {
    const size_t n = h->n;
    h->n = 0;
    return door_out(h->fd, h->b, n);
}

static void door_now(void) {
    if (s_hold) door_flush(s_hold);
}

static int door_send(httpd_handle_t srv, int fd, const char *p, size_t n, int flags) {
    (void)srv;
    (void)flags;
    hold_t *h = s_hold;
    if (h && h->fd == fd) {
        if (n > sizeof(h->b) - h->n && !door_flush(h)) return HTTPD_SOCK_ERR_FAIL;
        if (n <= sizeof(h->b)) {
            memcpy(h->b + h->n, p, n);
            h->n += n;
            return (int)n;
        }
    }
    return door_out(fd, p, n) ? (int)n : HTTPD_SOCK_ERR_FAIL;
}

static esp_err_t door_open(httpd_handle_t srv, int fd) {
    no_delay(fd);
    return httpd_sess_set_send_override(srv, fd, door_send);
}

static void tls_event(esp_https_server_user_cb_arg_t *a) {
    int fd;
    if (a->user_cb_state == HTTPD_SSL_USER_CB_SESS_CREATE && esp_tls_get_conn_sockfd((esp_tls_t *)a->tls, &fd) == ESP_OK) no_delay(fd);
}

static bool from_here(httpd_req_t *req) {
    struct sockaddr_storage a = {0};
    socklen_t len = sizeof(a);
    if (getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&a, &len) != 0) return false;
    if (a.ss_family == AF_INET) return ((const struct sockaddr_in *)&a)->sin_addr.s_addr == htonl(INADDR_LOOPBACK);
#if CONFIG_LWIP_IPV6
    if (a.ss_family == AF_INET6) {
        static const uint8_t kHere[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 127, 0, 0, 1 };
        return memcmp(&((const struct sockaddr_in6 *)&a)->sin6_addr, kHere, sizeof(kHere)) == 0;
    }
#endif
    return false;
}

/* At port 80 nothing is encrypted: only the relay in this board may use it. */
static esp_err_t h_door(httpd_req_t *req) {
    if (!from_here(req)) return h_redir(req);
    hold_t h;
    h.fd = httpd_req_to_sockfd(req);
    h.n = 0;
    xSemaphoreTake(s_one, portMAX_DELAY);
    s_hold = &h;
    esp_err_t err = ((esp_err_t (*)(httpd_req_t *))req->user_ctx)(req);
    s_hold = NULL;
    if (!door_flush(&h)) err = ESP_FAIL;
    mbedtls_platform_zeroize(h.b, sizeof(h.b));
    xSemaphoreGive(s_one);
    return err;
}

static const httpd_uri_t k_uris[] = {
    { "/",                    HTTP_GET,  h_index,        NULL },
    { "/api/auth",            HTTP_POST, h_auth,         NULL },
    { "/api/logout",          HTTP_POST, h_logout,       NULL },
    { "/api/status",          HTTP_GET,  h_status,       NULL },
    { "/api/logs",            HTTP_GET,  h_logs,         NULL },
    { "/api/diag",            HTTP_GET,  h_diag,         NULL },
    { "/api/wifi",            HTTP_GET,  h_wifi,         NULL },
    { "/api/wifi/scan",       HTTP_POST, h_wifi_scan,    NULL },
    { "/api/wifi/connect",    HTTP_POST, h_wifi_connect, NULL },
    { "/api/wifi/disconnect", HTTP_POST, h_wifi_disc,    NULL },
    { "/api/wifi/forget",     HTTP_POST, h_wifi_forget,  NULL },
    { "/api/peer",            HTTP_GET,  h_peer,         NULL },
    { "/api/peer",            HTTP_POST, h_peer,         NULL },
    { "/api/vpn",             HTTP_POST, h_vpn,          NULL },
    { "/api/relay",           HTTP_POST, h_relay,        NULL },
    { "/api/hotspot",         HTTP_GET,  h_hotspot_get,  NULL },
    { "/api/hotspot",         HTTP_POST, h_hotspot_post, NULL },
    { "/api/gh/releases",     HTTP_GET,  h_gh_rels,      NULL },
    { "/api/gh/action",       HTTP_POST, h_gh_action,    NULL },
    { "/api/settings",        HTTP_POST, h_settings,     NULL },
    { "/api/files",           HTTP_GET,  h_files,        NULL },
    { "/api/files/delete",    HTTP_POST, h_file_del,     NULL },
    { "/api/pubkey",          HTTP_POST, h_pubkey,       NULL },
    { "/api/system",          HTTP_POST, h_system,       NULL },
    { "/api/fs/list",         HTTP_GET,  h_fs_list,      NULL },
    { "/api/fs/index",        HTTP_GET,  h_fs_index,     NULL },
    { "/api/fs/get",          HTTP_GET,  h_fs_get,       NULL },
    { "/api/fs/put",          HTTP_POST, h_fs_put,       NULL },
    { "/api/fs/op",           HTTP_POST, h_fs_op,        NULL },
    { "/api/fs/save",         HTTP_POST, h_fs_save,      NULL },
    { "/api/app/push",        HTTP_POST, h_app_push,     NULL },
    { "/api/app/url",         HTTP_POST, h_app_url,      NULL },
    { "/api/app/status",      HTTP_GET,  h_app_status,   NULL },
    { "/api/app/action",      HTTP_POST, h_app_action,   NULL },
    { "/api/nvs",             HTTP_GET,  h_nvs_get,      NULL },
    { "/api/nvs",             HTTP_POST, h_nvs_post,     NULL },
    { "/api/destruct",        HTTP_POST, h_destruct,     NULL },
#if !RLP_HEADLESS
    { "/api/screen",          HTTP_GET,  h_screen,       NULL },
    { "/api/input",           HTTP_POST, h_input,        NULL },
#endif
};
#define URI_COUNT (sizeof(k_uris) / sizeof(k_uris[0]))

static esp_err_t add_uris(httpd_handle_t srv, esp_err_t (*first)(httpd_req_t *)) {
    esp_err_t err = ESP_OK;
    for (size_t i = 0; i < URI_COUNT && err == ESP_OK; ++i) {
        const httpd_uri_t u = { k_uris[i].uri, k_uris[i].method, first, (void *)k_uris[i].handler };
        err = httpd_register_uri_handler(srv, &u);
        if (err != ESP_OK) rlp_log_event(RLP_LOG_ERR, "web", "URI register fail (%s): %s", u.uri, esp_err_to_name(err));
    }
    return err;
}

static void start_redirect_server(void) {
    if (s_redir_srv) return;
    httpd_config_t rcfg = HTTPD_DEFAULT_CONFIG();
    rcfg.server_port = 80;
    rcfg.ctrl_port = ESP_HTTPD_DEF_CTRL_PORT;
    rcfg.stack_size = s_door ? 10240 : 3072;
    rcfg.open_fn = door_open;
    rcfg.max_open_sockets = s_door ? 3 : 2;
    rcfg.max_uri_handlers = s_door ? URI_COUNT + 1U : 1U;
    rcfg.lru_purge_enable = true;
    rcfg.uri_match_fn = httpd_uri_match_wildcard;

    if (httpd_start(&s_redir_srv, &rcfg) != ESP_OK) {
        s_redir_srv = NULL;
        return;
    }
    s_door_open = s_door;
    const httpd_uri_t redir_uri = { "/*", HTTP_GET, h_redir, NULL };
    if ((s_door && add_uris(s_redir_srv, h_door) != ESP_OK) || httpd_register_uri_handler(s_redir_srv, &redir_uri) != ESP_OK) {
        httpd_stop(s_redir_srv);
        s_redir_srv = NULL;
    }
}

static esp_err_t web_start_locked(void) {
    if (!rlp_vault_net_ok()) return ESP_ERR_INVALID_STATE;
    if (s_srv) return ESP_OK;
    bool ap_on = rlp_net_hotspot_info(NULL, NULL, NULL);
    bool sta_on = rlp_net_is_connected();
    if (!ap_on && (!rlp_cfg_get()->web_ui_enabled || !sta_on)) return ESP_ERR_INVALID_STATE;
    rlp_web_init_pin();

    esp_err_t tls_err = rlp_web_tls_ensure_ready();
    if (tls_err != ESP_OK) return tls_err;

    int64_t now = esp_timer_get_time();
    if (s_srv_fail_us != 0 && (now - s_srv_fail_us) < (10LL * 1000000LL)) {
        return ESP_ERR_INVALID_STATE;
    }

    size_t cert_len = 0, key_len = 0;
    const uint8_t *cert = rlp_web_tls_cert_der(&cert_len);
    const uint8_t *key = rlp_web_tls_key_der(&key_len);
    if (!cert || cert_len == 0 || !key || key_len == 0) return ESP_ERR_INVALID_STATE;

    httpd_ssl_config_t cfg = HTTPD_SSL_CONFIG_DEFAULT();
    cfg.servercert = cert;
    cfg.servercert_len = cert_len;
    cfg.prvtkey_pem = key;
    cfg.prvtkey_len = key_len;
    cfg.transport_mode = HTTPD_SSL_TRANSPORT_SECURE;
    cfg.port_secure = 443;
    cfg.session_tickets = false;
    cfg.tls_handshake_timeout_ms = 4000;
    cfg.httpd.ctrl_port = ESP_HTTPD_DEF_CTRL_PORT + 1;
    cfg.httpd.stack_size = 10240;
    cfg.httpd.max_open_sockets = 3;
    cfg.user_cb = tls_event;
    cfg.httpd.max_uri_handlers = URI_COUNT;
    cfg.httpd.lru_purge_enable = true;

    esp_err_t err = httpd_ssl_start(&s_srv, &cfg);
    if (err != ESP_OK) {
        s_srv = NULL;
        s_srv_fail_us = now;
        rlp_log_event(RLP_LOG_ERR, "web", "httpd_ssl_start fail: %s", esp_err_to_name(err));
        return err;
    }

    err = add_uris(s_srv, h_one);
    if (err != ESP_OK) {
        rlp_web_stop();
        s_srv_fail_us = now;
        return err;
    }

    s_srv_fail_us = 0;
    start_redirect_server();

    rlp_net_status_t ns;
    rlp_net_get_status(&ns);
    char ip[16] = "0.0.0.0";
    if (ns.connected && ns.ip[0]) memcpy(ip, ns.ip, sizeof(ip));
    else rlp_net_hotspot_info(NULL, NULL, ip);
    char fp_short[RLP_TLS_FP_SHORT_STR_LEN] = {0};
    rlp_web_tls_get_fp_short(fp_short);
    rlp_log_event(RLP_LOG_INFO, "web", "Web UI live at https://%s/ (cert %s)", ip, fp_short);
    return ESP_OK;
}

void rlp_web_relay_door(bool open) {
    if (!s_srv_lock || (open == s_door && (!s_redir_srv || s_door_open == open))) return;
    xSemaphoreTakeRecursive(s_srv_lock, portMAX_DELAY);
    s_door = open;
    if (s_redir_srv && s_door_open != open && httpd_stop(s_redir_srv) == ESP_OK) {
        s_redir_srv = NULL;
        start_redirect_server();
    }
    xSemaphoreGiveRecursive(s_srv_lock);
}

esp_err_t rlp_web_start(void) {
    if (!s_srv_lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTakeRecursive(s_srv_lock, portMAX_DELAY);
    esp_err_t err = web_start_locked();
    xSemaphoreGiveRecursive(s_srv_lock);
    return err;
}

void rlp_web_stop(void) {
    if (!s_srv_lock) return;
    xSemaphoreTakeRecursive(s_srv_lock, portMAX_DELAY);
    bool was_running = (s_srv != NULL || s_redir_srv != NULL);
    /* A failed stop leaves the server alive, so keep the handle and try again later. */
    if (s_redir_srv && httpd_stop(s_redir_srv) == ESP_OK) s_redir_srv = NULL;
    if (s_srv && httpd_ssl_stop(s_srv) == ESP_OK) s_srv = NULL;
    /* Often this is only a pause, because a download needs the memory: an open page stays signed in.
     * Switched off, or for a wipe (rlp_web_sign_out), it does not. */
    if (rlp_cfg_get()->web_ui_enabled == 0U) memset(s_sessions, 0, sizeof(s_sessions));
    else for (int i = 0; i < RLP_MAX_SESSIONS; ++i) s_sessions[i].owner = false;
    s_srv_fail_us = 0;
    if (was_running) {
        bool stopped = (s_srv == NULL && s_redir_srv == NULL);
        rlp_log_event(stopped ? RLP_LOG_INFO : RLP_LOG_WARN, "web",
                      stopped ? "Web UI stopped" : "Web UI stop failed");
    }
    xSemaphoreGiveRecursive(s_srv_lock);
}

void rlp_web_sign_out(void) {
    if (!s_srv_lock) return;
    xSemaphoreTakeRecursive(s_srv_lock, portMAX_DELAY);
    memset(s_sessions, 0, sizeof(s_sessions));
    xSemaphoreGiveRecursive(s_srv_lock);
}

bool rlp_web_is_running(void) { return s_srv != NULL; }
