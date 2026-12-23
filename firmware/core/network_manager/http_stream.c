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
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "network_manager/network_manager.h"
#include "rlp_brand.h"
#include "rlp_version.h"

static atomic_bool s_sntp_started = false;

static bool clock_ok(void) { return time(NULL) > 1700000000; }

static void sntp_end(void) {
    if (atomic_exchange(&s_sntp_started, false)) esp_sntp_stop();
}

bool rlp_http_ensure_sntp(uint32_t wait_ms) {
    /* Switched off: ask only when a download needs the time and there is none, then stop again. */
    const bool wanted = rlp_pref_get(RLP_PREF_AUTO_CLOCK) != 0U;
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

#define HS_PROGRESS 65536U /* Bytes since the last break that count as progress */

typedef struct {
    const rlp_http_stream_cfg_t *cfg;
    rlp_http_stream_res_t       *res;
    int                          want_status;
    uint32_t                     cur_clen;
    bool                         status_notified;
    bool                         insecure_redir;
    bool                         resp_started;
} hs_ctx_t;

static esp_err_t hs_evt_cb(esp_http_client_event_t *evt) {
    hs_ctx_t *h = (hs_ctx_t *)evt->user_data;
    if (!h) return ESP_OK;

    if (h->cfg->should_cancel && h->cfg->should_cancel(h->cfg->user)) {
        h->res->cancelled = true;
        return ESP_FAIL;
    }

    if (evt->event_id == HTTP_EVENT_HEADER_SENT || evt->event_id == HTTP_EVENT_REDIRECT) {
        h->cur_clen = 0;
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
        if (h->cfg->on_header) {
            h->cfg->on_header(h->cfg->user, evt->header_key, evt->header_value);
        }
        return ESP_OK;
    }

    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data && evt->data_len > 0) {
        int st = esp_http_client_get_status_code(evt->client);
        h->res->last_status = st;
        if (st != h->want_status) return ESP_OK;

        if (!h->status_notified) {
            h->status_notified = true;
            h->resp_started = true;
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
            return ESP_FAIL;
        }

        if (h->cfg->on_data && !h->cfg->on_data(h->cfg->user, (const uint8_t *)evt->data, (size_t)evt->data_len)) {
            h->res->aborted = true;
            return ESP_FAIL;
        }
        h->res->received += (uint32_t)evt->data_len;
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

    esp_err_t err = ESP_FAIL;
    uint32_t last_received = res->received;
    for (uint8_t attempt = 0; attempt <= cfg->max_retries; ++attempt) {
        if (attempt > 0) {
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
        esp_http_client_handle_t c = esp_http_client_init(&hcfg);
        if (!c) {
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
        }

        err = esp_http_client_perform(c);
        res->last_status = esp_http_client_get_status_code(c);
        esp_http_client_cleanup(c);

        if (res->cancelled || res->aborted || h.insecure_redir) break;

        uint32_t target = cfg->expected_size ? cfg->expected_size : res->total_len;
        if (err == ESP_OK && res->last_status == h.want_status &&
            (target == 0 || res->received == target)) {
            return ESP_OK;
        }
        if (err == ESP_OK) {
            /* Complete answer that is not the expected status/length. */
            err = ESP_ERR_INVALID_RESPONSE;
            if (res->last_status != h.want_status && res->last_status < 500) break;
        }
    }

    if (res->cancelled && !res->err[0]) {
        snprintf(res->err, sizeof(res->err), "Cancelled by user");
    } else if (!res->err[0]) {
        if (res->last_status >= 400) snprintf(res->err, sizeof(res->err), "HTTP %d", res->last_status);
        else snprintf(res->err, sizeof(res->err), "%.24s", esp_err_to_name(err));
    }
    return (err == ESP_OK) ? ESP_FAIL : err;
}
