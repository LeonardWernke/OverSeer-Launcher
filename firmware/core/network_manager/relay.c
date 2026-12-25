/*
 * Messages (docs/REMOTE_ACCESS.md, relay/page.js is the other side):
 *   'R', open: the board can take messages now. The relay keeps this one.
 *   'H' and 16 random bytes, open: the browser starts a visit. The board answers with 'H', 16 random bytes of its
 *   own and 16 bytes that prove that it has the key and means this visit.
 *   'X', open: the board could not read a message, the browser has to start again.
 *   All others are sealed with AES-256-GCM. Each direction has a key of its own, made from the secret and both
 *   random numbers, and its message number is the nonce: none can be read, changed, repeated or left out.
 *   'D', number of the request, bytes: a part of an HTTP request or answer. A new number is a new connection.
 *   'E', number: the board's web server ended the connection.   'K': the board took another 8 KB.
 */
#include "network_manager/relay.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "configuration_manager/configuration_manager.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "esp_transport.h"
#include "esp_transport_ssl.h"
#include "esp_transport_tcp.h"
#include "esp_transport_ws.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "lwip/sockets.h"
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"
#include "network_manager/http_stream.h"
#include "network_manager/network_manager.h"
#include "vault/vault_board.h"
#include "web_ui/web_server.h"

#define TAG_LEN   16U
#define PART      4096U
#define CAP       (PART + 2U + TAG_LEN)
#define CREDIT    8192U
#define PING_US   25000000LL
#define IDLE_US   180000000LL /* An open page asks every few seconds */
#define CLOCK_OK  1700000000
#define WAIT_MAX  300U

typedef struct {
    mbedtls_gcm_context gcm;
    uint32_t            no;
} way_t;

static SemaphoreHandle_t s_lock; /* Settings */
static rlp_relay_cfg_t   s_cfg;
static bool              s_loaded;
static volatile bool     s_run, s_task;
static volatile rlp_relay_state_t s_state = RLP_RELAY_WAIT;

/* Only the task */
static rlp_relay_cfg_t s_now;
static esp_transport_handle_t s_ws;
static way_t    s_tx, s_rx;
static bool     s_paired, s_proved;
static uint8_t *s_buf;
static int      s_web = -1;   /* To the web server of this board */
static uint8_t  s_id;
static uint32_t s_took;
static int64_t  s_heard;

static void lock(void) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void unlock(void) { xSemaphoreGive(s_lock); }

static void load(void) {
    if (s_loaded || rlp_vault_locked()) return;
    s_loaded = true;
    if (!rlp_sec_get_relay(&s_cfg, sizeof(s_cfg)) || !rlp_relayl_valid(&s_cfg)) mbedtls_platform_zeroize(&s_cfg, sizeof(s_cfg));
}

/* ---- Messages ---- */

static bool mac(const char *what, const uint8_t *theirs, const uint8_t *ours, uint8_t out[32]) {
    uint8_t in[40] = { 0 };
    memcpy(in, what, strlen(what));
    if (theirs) memcpy(in + 8, theirs, 16);
    if (ours) memcpy(in + 24, ours, 16);
    return mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), s_now.secret, sizeof(s_now.secret), in, sizeof(in), out) == 0;
}

static bool put(size_t n) {
    return esp_transport_ws_send_raw(s_ws, WS_TRANSPORT_OPCODES_BINARY | WS_TRANSPORT_OPCODES_FIN, (const char *)s_buf, (int)n, 10000) >= 0;
}

static bool nonce(way_t *w, uint8_t iv[12]) {
    if (w->no == UINT32_MAX) return false;
    memset(iv, 0, 12);
    memcpy(iv, &w->no, sizeof(w->no));
    w->no++;
    return true;
}

/* n bytes in s_buf */
static bool put_sealed(size_t n) {
    uint8_t iv[12];
    return nonce(&s_tx, iv) &&
           mbedtls_gcm_crypt_and_tag(&s_tx.gcm, MBEDTLS_GCM_ENCRYPT, n, iv, sizeof(iv), NULL, 0, s_buf, s_buf, TAG_LEN, s_buf + n) == 0 &&
           put(n + TAG_LEN);
}

static bool put_word(char kind) {
    s_buf[0] = (uint8_t)kind;
    s_buf[1] = s_id;
    return put_sealed(2);
}

static void web_close(void) {
    if (s_web >= 0) close(s_web);
    s_web = -1;
}

static void visit_end(void) {
    if (s_proved) rlp_log_event(RLP_LOG_INFO, "relay", "Visit over");
    s_paired = s_proved = false;
    web_close();
    if (s_state == RLP_RELAY_USED) s_state = RLP_RELAY_UP;
}

/* A context that had a key before does not take a new one: seen on the board, the next visit could not be read. */
static bool way_key(way_t *w, const uint8_t k[32]) {
    mbedtls_gcm_free(&w->gcm);
    mbedtls_gcm_init(&w->gcm);
    w->no = 0;
    return mbedtls_gcm_setkey(&w->gcm, MBEDTLS_CIPHER_ID_AES, k, 256) == 0;
}

static bool hello(void) {
    uint8_t theirs[16], ours[16], k[32];
    visit_end();
    memcpy(theirs, s_buf + 1, sizeof(theirs));
    rlp_vault_fill_random(ours, sizeof(ours));
    bool ok = mac("page", theirs, ours, k) && way_key(&s_rx, k);
    ok = ok && mac("board", theirs, ours, k) && way_key(&s_tx, k);
    mbedtls_platform_zeroize(k, sizeof(k));
    if (!ok) return false;
    s_took = 0;
    s_id = 0; /* The browser starts with 1 */
    s_paired = true;
    s_buf[0] = 'H';
    memcpy(s_buf + 1, ours, sizeof(ours));
    if (!mac("reply", theirs, ours, k)) return false;
    memcpy(s_buf + 17, k, 16);
    return put(33);
}

static bool web_open(void) {
    web_close();
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(80), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    s_web = socket(AF_INET, SOCK_STREAM, 0);
    if (s_web < 0) return false;
    const struct timeval t = { .tv_sec = 20 };
    setsockopt(s_web, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof(t));
    if (connect(s_web, (struct sockaddr *)&to, sizeof(to)) == 0) return true;
    web_close();
    return false;
}

static bool answer(void);

/* A message of n bytes in s_buf. false: the connection to the relay is broken. */
static bool take(size_t n) {
    if (n == 17U && s_buf[0] == 'H') return hello();
    uint8_t iv[12];
    if (!s_paired || n < 2U + TAG_LEN || !nonce(&s_rx, iv)) {
        s_buf[0] = 'X';
        return put(1);
    }
    n -= TAG_LEN;
    if (mbedtls_gcm_auth_decrypt(&s_rx.gcm, n, iv, sizeof(iv), NULL, 0, s_buf + n, TAG_LEN, s_buf, s_buf) != 0) {
        visit_end();
        s_buf[0] = 'X';
        return put(1);
    }
    s_heard = esp_timer_get_time();
    if (!s_proved) {
        s_proved = true;
        s_state = RLP_RELAY_USED;
        rlp_log_event(RLP_LOG_INFO, "relay", "A browser with the right key is there");
    }
    if (s_buf[0] != 'D') return true;
    const bool fresh = s_buf[1] != s_id;
    s_id = s_buf[1];
    bool ok = fresh ? web_open() : s_web >= 0;
    for (size_t at = 2; ok && at < n;) {
        const int m = send(s_web, s_buf + at, n - at, 0);
        if (m <= 0) ok = false;
        else at += (size_t)m;
    }
    s_took += (uint32_t)n;
    if (!ok) {
        const bool was = fresh || s_web >= 0;
        /* The web server can refuse a file before all of it is there. Its answer comes first. */
        for (int i = 0; i < 8 && s_web >= 0; ++i) if (!answer()) return false;
        if (was && s_web < 0 && !fresh) return true; /* answer() has said it */
        web_close();
        if (was && !put_word('E')) return false;
    }
    while (s_took >= CREDIT) {
        s_took -= CREDIT;
        if (!put_word('K')) return false;
    }
    return true;
}

/* What the web server answers. false: the connection to the relay is broken. */
static bool answer(void) {
    const int n = recv(s_web, s_buf + 2, PART, MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return true;
    if (n <= 0) {
        web_close();
        return put_word('E');
    }
    s_buf[0] = 'D';
    s_buf[1] = s_id;
    return put_sealed((size_t)n + 2U);
}

/* One message of the relay. false: broken. */
static bool receive(void) {
    int n = esp_transport_read(s_ws, (char *)s_buf, (int)CAP, 5000);
    if (n < 0) return false;
    const int all = esp_transport_ws_get_read_payload_len(s_ws);
    const ws_transport_opcodes_t op = esp_transport_ws_get_read_opcode(s_ws);
    if (op == WS_TRANSPORT_OPCODES_CLOSE || all > (int)CAP) return false;
    if (op != WS_TRANSPORT_OPCODES_BINARY) return true;
    while (n < all) {
        const int m = esp_transport_read(s_ws, (char *)s_buf + n, all - n, 5000);
        if (m <= 0) return false;
        n += m;
    }
    return n == 0 || take((size_t)n);
}

static void talk(void) {
    s_buf[0] = 'R'; /* esp_transport_ws overlooks a message that comes together with its greeting: the browser has to wait */
    if (!put(1)) return;
    int64_t ping = esp_timer_get_time();
    while (s_run) {
        int p = esp_transport_poll_read(s_ws, 0); /* Knows what TLS has read already */
        if (p == 0) {
            const int up = esp_transport_get_socket(s_ws);
            if (up < 0) return;
            fd_set r;
            FD_ZERO(&r);
            FD_SET(up, &r);
            if (s_web >= 0) FD_SET(s_web, &r);
            struct timeval t = { .tv_sec = 1 };
            if (select((up > s_web ? up : s_web) + 1, &r, NULL, NULL, &t) < 0) return;
            p = FD_ISSET(up, &r) ? 1 : 0;
        }
        if (p < 0 || (p > 0 && !receive())) return;
        if (s_web >= 0 && !answer()) return;
        const int64_t now = esp_timer_get_time();
        if (s_paired && s_proved && now - s_heard > IDLE_US) visit_end();
        if (now - ping > PING_US) {
            ping = now;
            if (esp_transport_ws_send_raw(s_ws, WS_TRANSPORT_OPCODES_PING | WS_TRANSPORT_OPCODES_FIN, NULL, 0, 5000) < 0) return;
        }
    }
}

/* true: the relay answered */
static bool call(bool first) {
    uint8_t room[32];
    char path[48] = "/v1/board/";
    if (!mac("room", NULL, NULL, room)) return false;
    for (size_t i = 0; i < 16U; ++i) snprintf(path + 10U + 2U * i, 3, "%02x", room[i]);
    esp_transport_handle_t way = s_now.plain ? esp_transport_tcp_init() : esp_transport_ssl_init();
    if (!way) return false;
    if (!s_now.plain) esp_transport_ssl_crt_bundle_attach(way, esp_crt_bundle_attach);
    bool up = false;
    s_ws = esp_transport_ws_init(way);
    if (s_ws) {
        esp_transport_ws_set_path(s_ws, path);
        s_state = RLP_RELAY_CALLING;
        up = esp_transport_connect(s_ws, s_now.host, s_now.port, 10000) == 0; /* Not a redirect */
        if (up) {
            s_state = RLP_RELAY_UP;
            rlp_log_event(RLP_LOG_INFO, "relay", "Connected");
            talk();
            rlp_log_event(RLP_LOG_INFO, "relay", "Connection ended");
        }
        else if (first) rlp_log_event(RLP_LOG_WARN, "relay", "No answer (errno %d), trying again", esp_transport_get_errno(s_ws));
        visit_end();
        esp_transport_close(s_ws);
        esp_transport_destroy(s_ws);
        s_ws = NULL;
    }
    esp_transport_destroy(way);
    return up;
}

static void task(void *arg) {
    (void)arg;
    s_buf = malloc(CAP);
    mbedtls_gcm_init(&s_tx.gcm);
    mbedtls_gcm_init(&s_rx.gcm);
    uint32_t wait = 2;
    while (s_buf && s_run) {
        wait = call(wait == 2U) ? 2U : wait < WAIT_MAX / 2U ? wait * 2U : WAIT_MAX;
        s_state = RLP_RELAY_WAIT;
        for (uint32_t i = 0; i < wait * 10U && s_run; ++i) vTaskDelay(pdMS_TO_TICKS(100));
    }
    mbedtls_gcm_free(&s_tx.gcm);
    mbedtls_gcm_free(&s_rx.gcm);
    mbedtls_platform_zeroize(&s_now, sizeof(s_now));
    free(s_buf);
    s_buf = NULL;
    s_task = false;
    vTaskDelete(NULL);
}

/* ---- Outside ---- */

void rlp_relay_tick(void) {
    lock();
    load();
    const bool on = s_cfg.ver != 0U && s_cfg.on != 0U && !rlp_vault_locked() && rlp_vault_net_ok() && rlp_net_is_connected() &&
                    rlp_web_is_running();
    if (on && !s_cfg.plain && time(NULL) < CLOCK_OK) rlp_http_ensure_sntp(0); /* The certificate has dates */
    if (!on) {
        s_run = false;
    } else if (!s_task && (s_cfg.plain || time(NULL) >= CLOCK_OK)) {
        s_now = s_cfg;
        s_run = s_task = true;
        s_state = RLP_RELAY_WAIT;
        if (xTaskCreate(task, "relay", 6144, NULL, 4, NULL) != pdPASS) s_run = s_task = false;
    } else if (s_task && memcmp(&s_now, &s_cfg, sizeof(s_cfg)) != 0) {
        s_run = false; /* Starts again with the new settings */
    }
    unlock();
}

static esp_err_t save(void) {
    const esp_err_t err = rlp_sec_set_relay(s_cfg.ver == 0U ? NULL : &s_cfg, sizeof(s_cfg));
    if (err != ESP_OK) s_loaded = false;
    return err;
}

const char *rlp_relay_set(const char *address) {
    if (rlp_vault_locked()) return "The vault is locked";
    rlp_relay_cfg_t c;
    memset(&c, 0, sizeof(c));
    const char *bad = rlp_relayl_address(address, &c);
    if (!bad) {
        rlp_vault_fill_random(c.secret, sizeof(c.secret));
        c.ver = c.on = 1;
        lock();
        s_cfg = c;
        s_loaded = true;
        if (save() != ESP_OK) bad = "Not saved";
        unlock();
    }
    mbedtls_platform_zeroize(&c, sizeof(c));
    return bad;
}

esp_err_t rlp_relay_enable(bool on) {
    lock();
    load();
    esp_err_t err = ESP_ERR_NOT_FOUND;
    if (s_cfg.ver != 0U) {
        s_cfg.on = on ? 1 : 0;
        err = save();
    }
    unlock();
    return err;
}

esp_err_t rlp_relay_forget(void) {
    lock();
    mbedtls_platform_zeroize(&s_cfg, sizeof(s_cfg));
    s_loaded = true;
    const esp_err_t err = save();
    unlock();
    return err;
}

bool rlp_relay_is_on(void) { return s_cfg.ver != 0U && s_cfg.on != 0U; }

rlp_relay_state_t rlp_relay_state(void) {
    return s_cfg.ver == 0U ? RLP_RELAY_NONE : s_cfg.on == 0U ? RLP_RELAY_OFF : s_task ? s_state : RLP_RELAY_WAIT;
}

const char *rlp_relay_state_text(rlp_relay_state_t s) {
    static const char *const k[] = { "Not set up", "Off", "Waits for the next try", "Calls the relay", "Connected", "In use" };
    return (unsigned)s < sizeof(k) / sizeof(k[0]) ? k[s] : "";
}

bool rlp_relay_link(char out[RLP_RELAY_LINK_MAX], char host[RLP_RELAY_HOST_MAX]) {
    lock();
    load();
    const bool there = s_cfg.ver != 0U;
    if (there) rlp_relayl_link(&s_cfg, out);
    if (host) memcpy(host, s_cfg.host, sizeof(s_cfg.host));
    unlock();
    return there;
}
