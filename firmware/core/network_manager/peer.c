#include "board.h"
#include "network_manager/peer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "network_manager/http_stream.h"
#include "network_manager/network_logic.h"
#include "network_manager/network_manager.h"
#include "nvs.h"
#include "update_manager/update_manager.h"
#include "web_ui/web_tls_logic.h"

#define NVS_NS    "seer_peer"
#define STACK     8192U
#define CHUNK     4096U
#define IDLE_US   900000000LL /* The other board signs us out after 30 minutes */
#define PIN_MAX   13U

typedef enum { CMD_NONE = 0, CMD_SIGN_IN, CMD_SEND, CMD_SCREEN, CMD_LEAVE } cmd_t;

static rlp_peer_status_t s_st;
static portMUX_TYPE      s_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile cmd_t    s_cmd;
static volatile bool     s_task, s_stop; /* s_stop: end the file or the picture */
static char              s_pin[PIN_MAX], s_token[68], s_csrf[68];
static char             *s_path;

/* Certificate: seen in this connection, and the one that was accepted */
static uint8_t s_seen[32], s_good[32];
static bool    s_pinned, s_wrong_cert;

/* The answer that comes in */
static char   s_text[320];
static size_t s_text_len;

#if !RLP_HEADLESS
static rlp_peer_dec_t    s_dec;
static bool              s_decode;
static uint8_t          *s_px;
static volatile bool     s_band_full, s_drawing;
static SemaphoreHandle_t s_band_free;
/* Touches in the order they came. A move replaces the move before it. */
static struct { bool down; uint16_t x, y; } s_ev[8];
static uint8_t s_ev_n;
#endif

/* ---- State ---- */

static void set(rlp_peer_state_t s, const char *msg) {
    portENTER_CRITICAL(&s_mux);
    s_st.state = s;
    strlcpy(s_st.msg, msg ? msg : "", sizeof(s_st.msg));
    portEXIT_CRITICAL(&s_mux);
}

void rlp_peer_get(rlp_peer_status_t *out) {
    portENTER_CRITICAL(&s_mux);
    *out = s_st;
    portEXIT_CRITICAL(&s_mux);
}

bool rlp_peer_busy(void) {
    const rlp_peer_state_t s = s_st.state;
    return s == RLP_PEER_LOOKING || s == RLP_PEER_SIGN_IN || s == RLP_PEER_SENDING || s == RLP_PEER_SCREEN;
}

/* The last board: its address and certificate. Both are public. */
static bool last_board(char host[RLP_PEER_HOST_MAX], uint8_t fp[32]) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t n = RLP_PEER_HOST_MAX, m = 32;
    const bool ok = nvs_get_str(h, "host", host, &n) == ESP_OK && nvs_get_blob(h, "fp", fp, &m) == ESP_OK && m == 32U;
    nvs_close(h);
    return ok;
}

static void keep_board(void) {
    char host[RLP_PEER_HOST_MAX];
    uint8_t fp[32];
    if (last_board(host, fp) && strcmp(host, s_st.host) == 0 && memcmp(fp, s_good, 32) == 0) return;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_str(h, "host", s_st.host) == ESP_OK && nvs_set_blob(h, "fp", s_good, 32) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

void rlp_peer_last_host(char out[RLP_PEER_HOST_MAX]) {
    uint8_t fp[32];
    if (!last_board(out, fp)) out[0] = '\0';
}

/* ---- Connection ---- */

/* The other board made its certificate itself, so nobody else vouches for it. It counts by its fingerprint.
 * TLS has checked by then that the other side holds the private key. */
static int check_cert(void *arg, mbedtls_x509_crt *crt, int depth, uint32_t *flags) {
    (void)arg;
    if (depth != 0) return 0;
    if (mbedtls_sha256(crt->raw.p, crt->raw.len, s_seen, 0) != 0) return MBEDTLS_ERR_X509_FATAL_ERROR;
    s_wrong_cert = s_pinned && memcmp(s_seen, s_good, 32) != 0;
    *flags = s_wrong_cert ? MBEDTLS_X509_BADCERT_OTHER : 0U;
    return 0;
}

static esp_err_t attach(void *conf) {
    static mbedtls_x509_crt none; /* Without a list of authorities, mbedTLS would not ask check_cert() */
    mbedtls_ssl_conf_ca_chain(conf, &none, NULL);
    mbedtls_ssl_conf_authmode(conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_verify(conf, check_cert, NULL);
    return ESP_OK;
}

#if !RLP_HEADLESS
static bool take_picture(const uint8_t *d, size_t n) {
    while (n > 0U) {
        bool full;
        const size_t k = rlp_peerl_feed(&s_dec, d, n, &full);
        if (s_dec.bad) return false;
        d += k;
        n -= k;
        if (!full) continue;
        s_band_full = true;
        while (xSemaphoreTake(s_band_free, pdMS_TO_TICKS(100)) != pdTRUE) {
            if (s_stop || s_cmd == CMD_LEAVE) return false;
        }
    }
    return true;
}
#endif

static esp_err_t on_http(esp_http_client_event_t *e) {
    if (e->event_id != HTTP_EVENT_ON_DATA) return ESP_OK;
#if !RLP_HEADLESS
    if (s_decode && esp_http_client_get_status_code(e->client) == 200) {
        if (!take_picture(e->data, (size_t)e->data_len)) s_decode = false;
        return ESP_OK;
    }
#endif
    const size_t room = sizeof(s_text) - 1U - s_text_len;
    const size_t n = (size_t)e->data_len < room ? (size_t)e->data_len : room;
    memcpy(s_text + s_text_len, e->data, n);
    s_text_len += n;
    s_text[s_text_len] = '\0';
    return ESP_OK;
}

static esp_http_client_handle_t open_client(void) {
    char url[RLP_PEER_HOST_MAX + 10U];
    snprintf(url, sizeof(url), "https://%s/", s_st.host);
    const esp_http_client_config_t c = {
        .url = url, .timeout_ms = 10000, .buffer_size = 2048, .buffer_size_tx = 1024, .event_handler = on_http,
        .crt_bundle_attach = attach, .skip_cert_common_name_check = true, .keep_alive_enable = true,
        .disable_auto_redirect = true,
    };
    rlp_http_turn_take();
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) rlp_http_turn_give();
    return h;
}

static void close_client(esp_http_client_handle_t h) {
    if (!h) return;
    esp_http_client_cleanup(h);
    rlp_http_turn_give();
}

/* The status code, or 0 without an answer. */
static int ask(esp_http_client_handle_t h, const char *path, const char *body) {
    char url[RLP_PEER_HOST_MAX + 48U];
    snprintf(url, sizeof(url), "https://%s%s", s_st.host, path);
    for (int i = 0; i < 2; ++i) {
        s_text_len = 0;
        s_text[0] = '\0';
        esp_http_client_set_url(h, url);
        esp_http_client_set_method(h, body ? HTTP_METHOD_POST : HTTP_METHOD_GET);
        esp_http_client_set_post_field(h, body, body ? (int)strlen(body) : 0);
        if (s_token[0]) {
            esp_http_client_set_header(h, "X-RLP-Token", s_token);
            esp_http_client_set_header(h, "X-RLP-CSRF", s_csrf);
        }
        if (esp_http_client_perform(h) == ESP_OK) return esp_http_client_get_status_code(h);
        const int code = esp_http_client_get_status_code(h);
        esp_http_client_close(h);
        if (code == 401) return code; /* The client calls that a failure, because it cannot sign in by itself */
        if (s_wrong_cert) break; /* Else the other side may only have closed an old connection */
    }
    return 0;
}

static const char *why(int code) {
    if (s_wrong_cert) return "Another certificate! Not the same board";
    switch (code) {
        case 0:   return "No answer. Check the address, and Web access there";
        case 401: return "Signed out. Connect again";
        case 403: return "Live screen is off on the other board";
        case 404: return "Not possible with that board, or no SD card";
        case 409: return "A file with this name is there already";
        case 429: return "Too many wrong PINs. Wait";
        default:  return "The other board refused it";
    }
}

/* ---- Jobs, in the task ---- */

static bool look(void) {
    esp_http_client_handle_t h = open_client();
    s_pinned = s_wrong_cert = false;
    const int code = h ? ask(h, "/api/status", NULL) : 0; /* 401 is the right answer: we are not signed in */
    close_client(h);
    if (code != 401 && code != 200) {
        set(RLP_PEER_FAILED, code == 0 ? why(0) : "This is not an OverSeer board");
        return false;
    }
    memcpy(s_good, s_seen, 32);
    s_pinned = true;
    char host[RLP_PEER_HOST_MAX], fp[RLP_TLS_FP_SHORT_STR_LEN];
    uint8_t old[32];
    const bool have = last_board(host, old), known = have && memcmp(old, s_good, 32) == 0;
    rlp_tls_format_fp_short(s_good, fp);
    portENTER_CRITICAL(&s_mux);
    s_st.known = known;
    strlcpy(s_st.fp, fp, sizeof(s_st.fp));
    portEXIT_CRITICAL(&s_mux);
    set(RLP_PEER_ASK_PIN, have && !known && strcmp(host, s_st.host) == 0 ? "Another certificate than last time!" : NULL);
    return true;
}

static void sign_in(void) {
    char body[40];
    snprintf(body, sizeof(body), "{\"pin\":\"%s\"}", s_pin);
    mbedtls_platform_zeroize(s_pin, sizeof(s_pin));
    esp_http_client_handle_t h = open_client();
    const int code = h ? ask(h, "/api/auth", body) : 0;
    close_client(h);
    mbedtls_platform_zeroize(body, sizeof(body));
    const bool ok = code == 200 && rlp_peerl_hex(s_text, "token", s_token, sizeof(s_token)) &&
                    rlp_peerl_hex(s_text, "csrf", s_csrf, sizeof(s_csrf));
    mbedtls_platform_zeroize(s_text, sizeof(s_text));
    if (ok) {
        keep_board();
        rlp_log_event(RLP_LOG_INFO, "peer", "Signed in at another board");
        set(RLP_PEER_READY, NULL);
    } else {
        set(code == 401 ? RLP_PEER_ASK_PIN : RLP_PEER_FAILED, code == 401 ? "Wrong PIN" : why(code));
    }
}

static int upload(esp_http_client_handle_t h, FILE *f, const char *path, uint32_t size) {
    char url[RLP_PEER_HOST_MAX + 48U + 3U * 64U];
    const int n = snprintf(url, sizeof(url), "https://%s", s_st.host);
    if (!rlp_peerl_put_path(path, url + n, sizeof(url) - (size_t)n)) return -1;
    uint8_t *buf = malloc(CHUNK);
    if (!buf) return -2;
    int code = 0;
    esp_http_client_set_url(h, url);
    esp_http_client_set_method(h, HTTP_METHOD_POST);
    esp_http_client_set_header(h, "X-RLP-Token", s_token);
    esp_http_client_set_header(h, "X-RLP-CSRF", s_csrf);
    if (esp_http_client_open(h, (int)size) == ESP_OK) {
        uint32_t left = size;
        while (left > 0U && !s_stop) {
            const size_t want = left < CHUNK ? left : CHUNK;
            if (fread(buf, 1, want, f) != want) {
                code = -3;
                break;
            }
            size_t at = 0;
            while (at < want) {
                const int w = esp_http_client_write(h, (const char *)buf + at, (int)(want - at));
                if (w <= 0) break;
                at += (size_t)w;
            }
            if (at < want) break; /* Refused: the answer says why */
            left -= want;
            s_st.done = size - left;
        }
        if (s_stop) code = -4;
        if (code == 0 && esp_http_client_fetch_headers(h) >= 0) {
            code = esp_http_client_get_status_code(h);
            if (left > 0U && code == 200) code = 0;
        }
        esp_http_client_close(h);
    }
    free(buf);
    return code;
}

static void send_file(void) {
    const char *slash = strrchr(s_path, '/');
    const char *msg = NULL;
    char text[64];
    if (!rlp_update_claim_op(RLP_FLASH_OP_SD_CARD)) {
        msg = "Wait for current job";
    } else {
        FILE *f = fopen(s_path, "rb");
        long size = -1;
        if (f && fseek(f, 0, SEEK_END) == 0) size = ftell(f);
        if (size < 0 || fseek(f, 0, SEEK_SET) != 0) {
            msg = "The file cannot be read";
        } else {
            s_st.total = (uint32_t)size;
            const int64_t t0 = esp_timer_get_time();
            esp_http_client_handle_t h = open_client();
            const int code = h ? upload(h, f, slash ? slash + 1 : s_path, (uint32_t)size) : -2;
            close_client(h);
            if (code == 200) {
                const uint32_t ms = (uint32_t)((esp_timer_get_time() - t0) / 1000) + 1U;
                snprintf(text, sizeof(text), "Sent. %lu KB/s", (unsigned long)((uint64_t)size * 1000U / 1024U / ms));
                msg = text;
            } else {
                msg = code == -1 ? "This name is too long" : code == -2 ? "Not enough memory" : code == -3 ? "The file cannot be read"
                      : code == -4 ? "Cancelled" : why(code);
            }
            rlp_log_event(code == 200 ? RLP_LOG_INFO : RLP_LOG_WARN, "peer", "File to another board: %d", code);
            if (code == 401 || s_wrong_cert) {
                set(RLP_PEER_FAILED, msg);
                msg = NULL;
            }
        }
        if (f) fclose(f);
        rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
    }
    if (msg) set(RLP_PEER_READY, msg);
}

#if !RLP_HEADLESS
static bool send_touches(esp_http_client_handle_t h) {
    char b[8U * 14U + 16U];
    size_t n = (size_t)snprintf(b, sizeof(b), "{\"e\":[");
    portENTER_CRITICAL(&s_mux);
    const uint8_t count = s_ev_n;
    for (uint8_t i = 0; i < count; ++i) { /* No printf here */
        const uint16_t v[2] = { s_ev[i].x, s_ev[i].y };
        b[n++] = '[';
        b[n++] = s_ev[i].down ? '1' : '0';
        for (int k = 0; k < 2; ++k) {
            b[n++] = ',';
            const uint16_t x = v[k] > 999U ? 999U : v[k];
            if (x >= 100U) b[n++] = (char)('0' + x / 100U);
            if (x >= 10U) b[n++] = (char)('0' + x / 10U % 10U);
            b[n++] = (char)('0' + x % 10U);
        }
        b[n++] = ']';
        b[n++] = ',';
    }
    s_ev_n = 0;
    portEXIT_CRITICAL(&s_mux);
    if (count == 0U) return true;
    memcpy(b + n - 1U, "]}", 3);
    const int code = ask(h, "/api/input", b);
    return code == 200 || code == 403;
}

static void show_screen(void) {
    const uint32_t cap = RLP_PEER_W_MAX * RLP_PEER_LINES * 2U;
    s_px = heap_caps_malloc(cap, MALLOC_CAP_DMA);
    esp_http_client_handle_t h = s_px ? open_client() : NULL;
    int code = h ? 200 : -2;
    bool all = true;
    while (code == 200 && !s_stop && s_cmd != CMD_LEAVE) {
        if (!send_touches(h)) {
            code = 0;
            break;
        }
        rlp_peerl_begin(&s_dec, s_px, cap);
        s_decode = true;
        code = ask(h, all ? "/api/screen?all=1" : "/api/screen", NULL);
        const bool good = s_decode;
        s_decode = false;
        if (code != 200) break;
        if (s_stop) break;
        if (!good || s_dec.got != sizeof(s_dec.head)) { /* Broken off in the middle */
            all = true;
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        s_st.live = s_dec.head[0];
        s_st.view_only = s_dec.head[1] != 2U;
        all = s_dec.head[0] != 0U; /* It hides something or sleeps: everything again after that */
        for (int i = 0; i < (s_dec.head[0] ? 10 : 2) && s_ev_n == 0U && !s_stop; ++i) vTaskDelay(pdMS_TO_TICKS(40));
    }
    close_client(h);
    portENTER_CRITICAL(&s_mux);
    s_band_full = false;
    portEXIT_CRITICAL(&s_mux);
    while (s_drawing) vTaskDelay(1);
    free(s_px);
    s_px = NULL;
    if (code == 200) set(RLP_PEER_READY, NULL);
    else if (code == 403 || code == 404 || code == -2) set(RLP_PEER_READY, code == -2 ? "Not enough memory" : why(code));
    else set(RLP_PEER_FAILED, why(code));
}

bool rlp_peer_band_take(rlp_peer_band_t *out) {
    portENTER_CRITICAL(&s_mux);
    s_drawing = s_band_full && !s_stop;
    portEXIT_CRITICAL(&s_mux);
    if (!s_drawing) return false;
    *out = (rlp_peer_band_t){ rlp_peerl_w(&s_dec), rlp_peerl_h(&s_dec), rlp_peerl_y(&s_dec), s_dec.band[1], s_px };
    return true;
}

void rlp_peer_band_give(void) {
    s_band_full = false;
    s_drawing = false;
    xSemaphoreGive(s_band_free);
}

void rlp_peer_touch(bool down, uint16_t x, uint16_t y) {
    portENTER_CRITICAL(&s_mux);
    uint8_t i = s_ev_n;
    if (down && i > 1U && s_ev[i - 1U].down && s_ev[i - 2U].down) --i; /* Only the newest move */
    if (i == sizeof(s_ev) / sizeof(s_ev[0])) --i;                      /* The end of a touch must not get lost */
    s_ev[i].down = down;
    s_ev[i].x = x;
    s_ev[i].y = y;
    s_ev_n = i + 1U;
    portEXIT_CRITICAL(&s_mux);
}
#endif

static void peer_task(void *arg) {
    (void)arg;
    int64_t last = esp_timer_get_time();
    bool go = look();
    while (go) {
        const cmd_t c = s_cmd;
        if (c == CMD_NONE) {
            vTaskDelay(pdMS_TO_TICKS(50));
            if (esp_timer_get_time() - last < IDLE_US) continue;
            break;
        }
        if (c == CMD_LEAVE) break;
        s_cmd = CMD_NONE;
        if (c == CMD_SIGN_IN) sign_in();
        else if (c == CMD_SEND) send_file();
#if !RLP_HEADLESS
        else if (c == CMD_SCREEN) show_screen();
#endif
        free(s_path);
        s_path = NULL;
        last = esp_timer_get_time();
        go = s_st.state != RLP_PEER_FAILED;
    }
    if (s_token[0]) { /* The session ends there, too */
        esp_http_client_handle_t h = open_client();
        if (h && !s_wrong_cert) ask(h, "/api/logout", "{}");
        close_client(h);
    }
    mbedtls_platform_zeroize(s_token, sizeof(s_token));
    mbedtls_platform_zeroize(s_csrf, sizeof(s_csrf));
    mbedtls_platform_zeroize(s_pin, sizeof(s_pin));
    if (s_st.state != RLP_PEER_FAILED) set(RLP_PEER_IDLE, NULL);
    s_cmd = CMD_NONE;
    s_task = false;
    vTaskDelete(NULL);
}

/* ---- Orders ---- */

esp_err_t rlp_peer_look(const char *host) {
    if (s_task) return ESP_ERR_INVALID_STATE;
    if (!rlp_net_is_connected()) return ESP_ERR_NOT_FOUND;
    char h[RLP_PEER_HOST_MAX];
    if (!rlp_peerl_host(host, h)) return ESP_ERR_INVALID_ARG;
#if !RLP_HEADLESS
    if (!s_band_free) s_band_free = xSemaphoreCreateBinary();
#endif
    portENTER_CRITICAL(&s_mux);
    memset(&s_st, 0, sizeof(s_st));
    strlcpy(s_st.host, h, sizeof(s_st.host));
    portEXIT_CRITICAL(&s_mux);
    set(RLP_PEER_LOOKING, NULL);
    s_cmd = CMD_NONE;
    s_task = true;
    if (xTaskCreate(peer_task, "peer", STACK, NULL, 4, NULL) == pdPASS) return ESP_OK;
    s_task = false;
    set(RLP_PEER_FAILED, "Not enough memory");
    return ESP_ERR_NO_MEM;
}

esp_err_t rlp_peer_sign_in(const char *pin) {
    if (s_st.state != RLP_PEER_ASK_PIN || !s_task) return ESP_ERR_INVALID_STATE;
    if (!rlp_netl_pin_ok(pin)) return ESP_ERR_INVALID_ARG;
    strlcpy(s_pin, pin, sizeof(s_pin));
    set(RLP_PEER_SIGN_IN, NULL);
    s_cmd = CMD_SIGN_IN;
    return ESP_OK;
}

esp_err_t rlp_peer_send(const char *path) {
    if (s_st.state != RLP_PEER_READY || !s_task || s_path) return ESP_ERR_INVALID_STATE;
    s_path = strdup(path);
    if (!s_path) return ESP_ERR_NO_MEM;
    s_stop = false;
    s_st.done = s_st.total = 0;
    set(RLP_PEER_SENDING, NULL);
    s_cmd = CMD_SEND;
    return ESP_OK;
}

esp_err_t rlp_peer_screen(bool on) {
#if RLP_HEADLESS
    (void)on;
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (!on) {
        s_stop = true;
        return ESP_OK;
    }
    if (s_st.state != RLP_PEER_READY || !s_task) return ESP_ERR_INVALID_STATE;
    s_stop = false;
    s_ev_n = 0;
    s_st.live = 0;
    s_band_full = false;
    xSemaphoreTake(s_band_free, 0);
    set(RLP_PEER_SCREEN, NULL);
    s_cmd = CMD_SCREEN;
    return ESP_OK;
#endif
}

void rlp_peer_cancel(void) { s_stop = true; }

void rlp_peer_leave(void) {
    s_stop = true;
    if (s_task) s_cmd = CMD_LEAVE;
    else set(RLP_PEER_IDLE, NULL);
}
