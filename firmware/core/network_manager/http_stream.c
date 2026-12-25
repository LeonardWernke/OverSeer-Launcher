#include "network_manager/http_stream.h"
#include "app_manager/app_prefs.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_sntp.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/platform.h"
#include "lwip/sockets.h"
#include "network_manager/network_manager.h"
#include "network_manager/relay.h"
#include "network_manager/vpn.h"
#include "web_ui/web_server.h"
#include "rlp_brand.h"
#include "rlp_version.h"

static atomic_bool s_sntp_started = false;

static bool clock_ok(void) { return time(NULL) > 1700000000; }

static void sntp_end(void) {
    if (atomic_exchange(&s_sntp_started, false)) esp_sntp_stop();
}

bool rlp_http_ensure_sntp(uint32_t wait_ms) {
    /* Switched off: ask only when a download needs the time and there is none, then stop again. */
    const bool wanted = rlp_pref_get(RLP_PREF_AUTO_CLOCK) != 0U || rlp_vpn_is_on() || rlp_relay_is_on();
    if (!wanted && (clock_ok() || wait_ms == 0U)) return clock_ok();
    /* The time survives a restart, but it drifts: always ask the network once. */
    if (!atomic_exchange(&s_sntp_started, true)) {
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "0.pool.ntp.org");
        esp_sntp_setservername(1, "1.pool.ntp.org");
        esp_sntp_init();
        rlp_log_event(RLP_LOG_INFO, "net", "SNTP sync started");
    }
    for (uint32_t i = 0; !clock_ok() && i < wait_ms / 250U; ++i) vTaskDelay(pdMS_TO_TICKS(250));
    if (!wanted) sntp_end();
    return clock_ok();
}

void rlp_http_clock_changed(void) {
    if (rlp_pref_get(RLP_PREF_AUTO_CLOCK) == 0U) sntp_end();
    else if (rlp_net_is_connected()) rlp_http_ensure_sntp(0);
}

/* ---- memory for secure connections ----
 * Each one needs about 35 KB, more while it starts. Two of them left a 4 MB ESP32 with 2 KB, and the
 * card driver crashed. So requests take turns, unless the board has much more memory. A background
 * request makes room for the others: it closes its connection and goes on later where it stopped. */
#define TLS_ROOM_FOR_TWO 140000U
/* The receive buffer stays reserved while requests run: later the memory has no piece of this size. */
#define TLS_BLOCK_MIN 12000U
#define TLS_BLOCK_MAX 17408U

static SemaphoreHandle_t s_lock = NULL;
static StaticSemaphore_t s_lock_mem;
static uint8_t           s_active = 0;  /* Open connections, with s_lock */
static atomic_int        s_waiting = 0; /* Requests of the user that wait for a turn */
static uint8_t          *s_block = NULL;
static uint8_t           s_block_users = 0;
static atomic_bool       s_block_used = false;

static void *tls_calloc(size_t n, size_t sz) {
    size_t len;
    if (__builtin_mul_overflow(n, sz, &len)) return NULL;
    if (len >= TLS_BLOCK_MIN && len <= TLS_BLOCK_MAX && !atomic_exchange(&s_block_used, true)) {
        if (s_block) return memset(s_block, 0, len);
        atomic_store(&s_block_used, false);
    }
    return calloc(n, sz);
}

static void tls_free(void *p) {
    if (p && p == s_block) atomic_store(&s_block_used, false);
    else free(p);
}

void rlp_http_stream_init(void) {
    if (s_lock) return;
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_mem);
    mbedtls_platform_set_calloc_free(tls_calloc, tls_free);
}

static void block_hold(bool on) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (on) {
        if (s_block_users++ == 0U && !s_block) s_block = malloc(TLS_BLOCK_MAX);
    } else if (--s_block_users == 0U && !atomic_exchange(&s_block_used, true)) {
        free(s_block);
        s_block = NULL;
        atomic_store(&s_block_used, false);
    }
    xSemaphoreGive(s_lock);
}

bool rlp_http_room_for_two(void) { return esp_get_free_heap_size() >= TLS_ROOM_FOR_TWO; }

/* A page open in a browser holds a secure connection too. Too little memory left for another one: the
 * UI loop switches the web server off (rlp_http_wants_web_off) until a moment after the request. */
#define WEB_ROOM      90000U /* A browser can also come back in the middle of the request */
#define WEB_OFF_WAIT  3000
#define WEB_OFF_AFTER pdMS_TO_TICKS(3000)
static atomic_bool       s_web_off = false;
static volatile uint32_t s_ended = 0; /* Tick count */

static void make_room(void) {
    if (!rlp_web_is_running() || esp_get_free_heap_size() >= WEB_ROOM) return;
    atomic_store(&s_web_off, true);
    for (int ms = 0; ms < WEB_OFF_WAIT && rlp_web_is_running(); ms += 50) vTaskDelay(pdMS_TO_TICKS(50));
}

bool rlp_http_wants_web_off(void) {
    if (!atomic_load(&s_web_off)) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_active == 0U && xTaskGetTickCount() - s_ended > WEB_OFF_AFTER) atomic_store(&s_web_off, false);
    xSemaphoreGive(s_lock);
    return atomic_load(&s_web_off);
}

static bool turn_try(void) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool ok = s_active == 0U || rlp_http_room_for_two();
    if (ok) s_active++;
    xSemaphoreGive(s_lock);
    return ok;
}

void rlp_http_turn_take(void) {
    atomic_fetch_add(&s_waiting, 1);
    while (!turn_try()) vTaskDelay(pdMS_TO_TICKS(50));
    atomic_fetch_sub(&s_waiting, 1);
    make_room();
}

void rlp_http_turn_give(void) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_active--;
    s_ended = xTaskGetTickCount();
    xSemaphoreGive(s_lock);
}

/* False: cancelled while it waited. */
static bool turn_for(const rlp_http_stream_cfg_t *cfg) {
    if (!cfg->background) atomic_fetch_add(&s_waiting, 1);
    bool ok = false;
    while (!(cfg->should_cancel && cfg->should_cancel(cfg->user))) {
        if ((!cfg->background || atomic_load(&s_waiting) == 0) && turn_try()) {
            ok = true;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (!cfg->background) atomic_fetch_sub(&s_waiting, 1);
    if (ok) make_room();
    return ok;
}

#define HS_PROGRESS 65536U /* Bytes since the last break that count as progress */

typedef struct {
    const rlp_http_stream_cfg_t *cfg;
    rlp_http_stream_res_t       *res;
    int                          want_status;
    uint32_t                     cur_clen;
    bool                         status_notified;
    bool                         insecure_redir;
    bool                         resp_started;
    bool                         paused;
    bool                         stopped;
    char                         new_etag[64];
    bool                         can_resume; /* The server said that it knows Range */
} hs_ctx_t;

/* esp_http_client ignores what the data callback returns and would read on to the end of the file. */
/* The TLS code can wait for the rest of a block much longer than the timeout: 48 s were seen, and a
 * cancel waits as long. rlp_http_stream_watch() ends such a connection, and the retry goes on from
 * there. It only looks at a request while its answer comes in, when nothing else closes the socket. */
#define STALL_MS        20000U
#define STALL_CANCEL_MS 1500U
#define WATCH_MAX       3U
static struct {
    esp_http_client_handle_t     client;
    const rlp_http_stream_cfg_t *cfg;
    uint32_t                     last; /* Tick count of the last data */
} s_watch[WATCH_MAX];

static void watch_off(esp_http_client_handle_t c) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < WATCH_MAX; ++i) if (s_watch[i].client == c) s_watch[i].client = NULL;
    xSemaphoreGive(s_lock);
}

static void watch_data(esp_http_client_handle_t c, const rlp_http_stream_cfg_t *cfg) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t at = WATCH_MAX;
    for (size_t i = 0; i < WATCH_MAX; ++i) {
        if (s_watch[i].client == c) { at = i; break; }
        if (!s_watch[i].client && at == WATCH_MAX) at = i;
    }
    if (at < WATCH_MAX) {
        s_watch[at].client = c;
        s_watch[at].cfg = cfg;
        s_watch[at].last = xTaskGetTickCount();
    }
    xSemaphoreGive(s_lock);
}

void rlp_http_stream_watch(void) {
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < WATCH_MAX; ++i) {
        if (!s_watch[i].client) continue;
        const rlp_http_stream_cfg_t *cfg = s_watch[i].cfg;
        const uint32_t ms = pdTICKS_TO_MS(xTaskGetTickCount() - s_watch[i].last);
        if (ms < STALL_CANCEL_MS || (ms < STALL_MS && !(cfg->should_cancel && cfg->should_cancel(cfg->user)))) continue;
        const int fd = esp_http_client_get_socket(s_watch[i].client);
        if (fd >= 0) shutdown(fd, SHUT_RDWR); /* The waiting read returns with an error */
        s_watch[i].client = NULL;
    }
    xSemaphoreGive(s_lock);
}

static esp_err_t stop_reading(hs_ctx_t *h, esp_http_client_event_t *evt) {
    watch_off(evt->client);
    h->stopped = true;
    esp_http_client_close(evt->client);
    return ESP_FAIL;
}

static esp_err_t hs_evt_cb(esp_http_client_event_t *evt) {
    hs_ctx_t *h = (hs_ctx_t *)evt->user_data;
    if (!h) return ESP_OK;
    if (h->stopped) return ESP_FAIL;

    if (h->cfg->should_cancel && h->cfg->should_cancel(h->cfg->user)) {
        h->res->cancelled = true;
        return evt->event_id == HTTP_EVENT_ON_DATA ? stop_reading(h, evt) : ESP_FAIL;
    }

    if (evt->event_id == HTTP_EVENT_HEADER_SENT || evt->event_id == HTTP_EVENT_REDIRECT) {
        h->cur_clen = 0;
        h->new_etag[0] = '\0';
        h->status_notified = false;
        h->insecure_redir = false;
        return ESP_OK;
    }

    if (evt->event_id == HTTP_EVENT_ON_HEADER && evt->header_key && evt->header_value) {
        if (strcasecmp(evt->header_key, "Location") == 0 &&
            strncasecmp(evt->header_value, "http://", 7) == 0) {
            h->insecure_redir = true;
            snprintf(h->res->err, sizeof(h->res->err), "Insecure redirect refused");
            return ESP_FAIL;
        }
        if (strcasecmp(evt->header_key, "Content-Length") == 0) {
            unsigned long v = strtoul(evt->header_value, NULL, 10);
            if (v > 0 && v <= UINT32_MAX) h->cur_clen = (uint32_t)v;
        }
        if (strcasecmp(evt->header_key, "ETag") == 0 && evt->header_value[0] == '"' &&
            strlen(evt->header_value) < sizeof(h->new_etag)) { /* A weak one (W/) is no proof */
            strcpy(h->new_etag, evt->header_value);
        }
        if (strcasecmp(evt->header_key, "Accept-Ranges") == 0) {
            h->can_resume = strcasecmp(evt->header_value, "bytes") == 0;
        }
        if (h->cfg->on_header) {
            h->cfg->on_header(h->cfg->user, evt->header_key, evt->header_value);
        }
        return ESP_OK;
    }

    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data && evt->data_len > 0) {
        int st = esp_http_client_get_status_code(evt->client);
        h->res->last_status = st;
        if (h->want_status == 206 && st == 200) { /* The whole file: it has changed */
            h->res->changed = true;
            return stop_reading(h, evt);
        }
        if (st != h->want_status) return ESP_OK;
        watch_off(evt->client); /* Writing the data can take long, too */

        if (!h->status_notified) {
            h->status_notified = true;
            h->resp_started = true;
            if (st == 200) strcpy(h->res->etag, h->new_etag);
            if (st == 206 && h->cur_clen > 0 && h->res->total_len > 0 &&
                h->cur_clen != h->res->total_len - h->res->received) {
                h->res->changed = true;
                return stop_reading(h, evt);
            }
            if (st == 200 && h->cur_clen > 0 && h->res->total_len == 0) {
                h->res->total_len = h->cur_clen;
            }
            if (h->cfg->on_status) {
                h->cfg->on_status(h->cfg->user, st, h->res->total_len);
            }
        }

        uint32_t limit = h->cfg->expected_size ? h->cfg->expected_size : h->res->total_len;
        if (limit > 0 && (uint32_t)evt->data_len > limit - h->res->received) {
            h->res->aborted = true;
            snprintf(h->res->err, sizeof(h->res->err), "File larger than expected");
            return stop_reading(h, evt);
        }

        if (h->cfg->on_data && !h->cfg->on_data(h->cfg->user, (const uint8_t *)evt->data, (size_t)evt->data_len)) {
            h->res->aborted = true;
            return stop_reading(h, evt);
        }
        h->res->received += (uint32_t)evt->data_len;
        if (h->res->total_len == 0U || h->res->received < h->res->total_len) watch_data(evt->client, h->cfg);
        if (h->cfg->background && h->can_resume && h->res->received < h->res->total_len &&
            atomic_load(&s_waiting) > 0 && !rlp_http_room_for_two()) {
            h->paused = true;
            return stop_reading(h, evt);
        }
    }
    return ESP_OK;
}

static bool wait_retry(const rlp_http_stream_cfg_t *cfg, uint32_t delay_ms) {
    uint32_t waited = 0;
    while (waited < delay_ms) {
        if (cfg->should_cancel && cfg->should_cancel(cfg->user)) return false;
        uint32_t step = (delay_ms - waited < 250U) ? (delay_ms - waited) : 250U;
        vTaskDelay(pdMS_TO_TICKS(step));
        waited += step;
    }
    for (int i = 0; i < 120; ++i) {
        if (cfg->should_cancel && cfg->should_cancel(cfg->user)) return false;
        if (rlp_net_is_connected()) return true;
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    return false;
}

esp_err_t rlp_http_stream_get(const rlp_http_stream_cfg_t *cfg, rlp_http_stream_res_t *res) {
    if (!cfg || !res || !cfg->url) return ESP_ERR_INVALID_ARG;
    memset(res, 0, sizeof(*res));
    res->received = cfg->resume_from;
    res->total_len = cfg->expected_size;
    if (cfg->etag && cfg->resume_from > 0) snprintf(res->etag, sizeof(res->etag), "%s", cfg->etag);

    if (strncmp(cfg->url, "https://", 8) != 0) {
        snprintf(res->err, sizeof(res->err), "HTTPS only");
        return ESP_ERR_INVALID_ARG;
    }
    if (!rlp_net_is_connected()) {
        snprintf(res->err, sizeof(res->err), "Offline");
        return ESP_ERR_INVALID_STATE;
    }

    uint32_t timeout_ms = cfg->timeout_ms ? cfg->timeout_ms : 30000U;
    uint16_t buf_size = cfg->buf_size ? cfg->buf_size : 4096U;
    const char *ua = cfg->user_agent ? cfg->user_agent : RLP_BRAND_NAME;

    hs_ctx_t h;
    memset(&h, 0, sizeof(h));
    h.cfg = cfg;
    h.res = res;

    block_hold(true);
    esp_err_t err = ESP_FAIL;
    uint32_t last_received = res->received;
    for (uint8_t attempt = 0; attempt <= cfg->max_retries; ++attempt) {
        if (h.paused) { /* Not a failure: go on when the others are done */
            h.paused = false;
        } else if (attempt > 0) {
            /* A weak link breaks often but gets on: give up only when it stands still. */
            if (res->received - last_received >= HS_PROGRESS) attempt = 1;
            last_received = res->received;
            rlp_log_event(RLP_LOG_WARN, "net", "HTTP interrupted at %lu B (HTTP=%d %s); retry %u/%u",
                          (unsigned long)res->received, res->last_status,
                          esp_err_to_name(err), (unsigned)attempt, (unsigned)cfg->max_retries);
            if (!wait_retry(cfg, 1000U * (uint32_t)attempt)) {
                if (cfg->should_cancel && cfg->should_cancel(cfg->user)) {
                    res->cancelled = true;
                }
                break;
            }
        }

        h.want_status = (res->received > 0) ? 206 : 200;
        h.cur_clen = 0;
        h.status_notified = false;
        h.insecure_redir = false;
        h.resp_started = false;
        h.stopped = false;

        esp_http_client_config_t hcfg = {
            .url = cfg->url,
            .timeout_ms = (int)timeout_ms,
            .buffer_size = buf_size,
            .buffer_size_tx = 2048,
            .disable_auto_redirect = false,
            .max_redirection_count = 5,
            .event_handler = hs_evt_cb,
            .user_data = &h,
            .crt_bundle_attach = esp_crt_bundle_attach,
        };
        if (!turn_for(cfg)) {
            res->cancelled = true;
            break;
        }
        esp_http_client_handle_t c = esp_http_client_init(&hcfg);
        if (!c) {
            rlp_http_turn_give();
            err = ESP_ERR_NO_MEM;
            continue;
        }
        esp_http_client_set_header(c, "User-Agent", ua);
        esp_http_client_set_header(c, "Accept-Encoding", "identity");
        if (cfg->accept && cfg->accept[0]) {
            esp_http_client_set_header(c, "Accept", cfg->accept);
        }
        if (cfg->auth_bearer && cfg->auth_bearer[0]) {
            char auth[144];
            snprintf(auth, sizeof(auth), "Bearer %s", cfg->auth_bearer);
            esp_http_client_set_header(c, "Authorization", auth);
            memset(auth, 0, sizeof(auth));
        }
        if (res->received > 0) {
            char range[32];
            snprintf(range, sizeof(range), "bytes=%lu-", (unsigned long)res->received);
            esp_http_client_set_header(c, "Range", range);
            if (res->etag[0]) esp_http_client_set_header(c, "If-Range", res->etag);
        }

        err = esp_http_client_perform(c);
        watch_off(c);
        res->last_status = esp_http_client_get_status_code(c);
        esp_http_client_cleanup(c);
        rlp_http_turn_give();

        if (res->last_status == 416 && h.want_status == 206) res->changed = true;
        if (res->cancelled || res->aborted || res->changed || h.insecure_redir) break;
        if (h.paused) {
            attempt--; /* The loop adds one again */
            continue;
        }

        uint32_t target = cfg->expected_size ? cfg->expected_size : res->total_len;
        if (err == ESP_OK && res->last_status == h.want_status &&
            (target == 0 || res->received == target)) {
            block_hold(false);
            return ESP_OK;
        }
        if (err == ESP_OK) {
            /* Complete answer that is not the expected status/length. */
            err = ESP_ERR_INVALID_RESPONSE;
            if (res->last_status != h.want_status && res->last_status < 500) break;
        }
    }

    block_hold(false);

    if (res->cancelled && !res->err[0]) {
        snprintf(res->err, sizeof(res->err), "Cancelled by user");
    } else if (res->changed) {
        snprintf(res->err, sizeof(res->err), "File changed on the server");
    } else if (!res->err[0]) {
        if (res->last_status >= 400) snprintf(res->err, sizeof(res->err), "HTTP %d", res->last_status);
        else snprintf(res->err, sizeof(res->err), "%.24s", esp_err_to_name(err));
    }
    return (err == ESP_OK) ? ESP_FAIL : err;
}
