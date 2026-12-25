#include "app_manager/app_catalog.h"

#include "board.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_manager/app_catalog_logic.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "network_manager/http_stream.h"
#include "network_manager/network_manager.h"

#define RLP_CAT_API_BASE  "https://api.launcherhub.net/firmwares"
#define RLP_CAT_TASK_STK  8192U
/* The server always answers with pages of 100, whatever page_size asks for. */
#define RLP_CAT_SRV_PAGE  100U
#define RLP_CAT_PER_SRV   (RLP_CAT_SRV_PAGE / RLP_CAT_PAGE_ITEMS)

typedef struct {
    bool                 is_versions;
    char                 fid[40];
    char                 url[320];
    rlp_cat_parser_t     parser;
    rlp_cat_l_item_t    *items;
    rlp_cat_l_version_t *versions;
    bool                 parse_err;
} cat_job_t;

static portMUX_TYPE      s_init_mux = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t s_lock = NULL;
static rlp_cat_state_t   s_state = RLP_CAT_IDLE;
static char              s_msg[64];
static rlp_cat_item_t   *s_items = NULL;
static size_t            s_item_count = 0;
static uint16_t          s_total = 0;
static rlp_cat_version_t *s_versions = NULL;
static size_t            s_ver_count = 0;
static bool              s_running = false;
static bool              s_discard = false; /* Released while loading */
static cat_job_t        *s_next_job = NULL; /* Latest request queued behind running job */

static void free_cat_job(cat_job_t *j) {
    if (!j) return;
    free(j->items);
    free(j->versions);
    free(j);
}

static void ensure_lock(void) {
    if (s_lock) return;
    SemaphoreHandle_t m = xSemaphoreCreateMutex();
    portENTER_CRITICAL(&s_init_mux);
    if (!s_lock) {
        s_lock = m;
        m = NULL;
    }
    portEXIT_CRITICAL(&s_init_mux);
    if (m) vSemaphoreDelete(m);
}

static bool cat_on_data(void *user, const uint8_t *data, size_t len) {
    cat_job_t *j = (cat_job_t *)user;
    if (rlp_cat_parser_feed(&j->parser, data, len) != RLP_CAT_PARSE_OK) {
        j->parse_err = true;
        return false;
    }
    return true;
}

static void cat_task(void *arg) {
    cat_job_t *j = (cat_job_t *)arg;
    for (;;) {
        rlp_cat_state_t new_state = RLP_CAT_FAILED;
        char msg[64] = "Request failed";

        if (!rlp_net_is_connected()) {
            snprintf(msg, sizeof(msg), "Offline");
        } else if (!rlp_http_ensure_sntp(15000)) {
            snprintf(msg, sizeof(msg), "Clock sync failed");
        } else {
            rlp_http_stream_cfg_t cfg = {
                .url = j->url,
                .accept = "application/json",
                .timeout_ms = 20000,
                .buf_size = 4096,
                .max_retries = 1,
                .user = j,
                .on_data = cat_on_data,
            };
            rlp_http_stream_res_t res;
            esp_err_t err = rlp_http_stream_get(&cfg, &res);
            if (err == ESP_OK && !j->parse_err &&
                rlp_cat_parser_finish(&j->parser) == RLP_CAT_PARSE_OK) {
                new_state = RLP_CAT_READY;
                msg[0] = '\0';
            } else if (j->parse_err) {
                snprintf(msg, sizeof(msg), "Bad catalog response");
            } else if (res.err[0]) {
                snprintf(msg, sizeof(msg), "%.63s", res.err);
            }
        }

        ensure_lock();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_next_job) {
            cat_job_t *next = s_next_job;
            s_next_job = NULL;
            s_discard = false;
            s_state = RLP_CAT_LOADING;
            snprintf(s_msg, sizeof(s_msg), "Loading...");
            xSemaphoreGive(s_lock);
            free_cat_job(j);
            j = next;
            continue;
        }
        if (s_discard) {
            s_running = false;
            s_discard = false;
            xSemaphoreGive(s_lock);
            free_cat_job(j);
            break;
        }
        if (new_state == RLP_CAT_READY) {
            if (!j->is_versions) {
                free(s_items);
                s_items = (rlp_cat_item_t *)calloc(j->parser.item_count ? j->parser.item_count : 1,
                                                   sizeof(*s_items));
                s_item_count = 0;
                if (s_items) {
                    for (size_t i = 0; i < j->parser.item_count; ++i) {
                        memcpy(s_items[i].fid, j->items[i].fid, sizeof(s_items[i].fid));
                        memcpy(s_items[i].name, j->items[i].name, sizeof(s_items[i].name));
                        memcpy(s_items[i].author, j->items[i].author, sizeof(s_items[i].author));
                    }
                    s_item_count = j->parser.item_count;
                    s_total = j->parser.total;
                }
            } else {
                free(s_versions);
                s_versions = (rlp_cat_version_t *)calloc(j->parser.ver_count ? j->parser.ver_count : 1,
                                                         sizeof(*s_versions));
                s_ver_count = 0;
                if (s_versions) {
                    size_t n = 0;
                    for (size_t i = 0; i < j->parser.ver_count; ++i) {
                        if (strncmp(j->versions[i].url, "https://", 8) != 0) continue;
                        memcpy(s_versions[n].version, j->versions[i].version, sizeof(s_versions[n].version));
                        memcpy(s_versions[n].date, j->versions[i].date, sizeof(s_versions[n].date));
                        memcpy(s_versions[n].url, j->versions[i].url, sizeof(s_versions[n].url));
                        rlp_cat_swap_board(j->fid, s_versions[n].url, sizeof(s_versions[n].url));
                        s_versions[n].file_size = j->versions[i].file_size;
                        s_versions[n].app_size = j->versions[i].app_size;
                        s_versions[n].data_size = j->versions[i].data_size;
                        n++;
                    }
                    s_ver_count = n;
                }
            }
        }
        s_state = new_state;
        snprintf(s_msg, sizeof(s_msg), "%.63s", msg);
        s_running = false;
        s_discard = false;
        xSemaphoreGive(s_lock);

        free_cat_job(j);
        break;
    }
    vTaskDelete(NULL);
}

static esp_err_t start_cat_job(cat_job_t *j) {
    ensure_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_running) {
        cat_job_t *dropped = s_next_job;
        s_next_job = j;
        s_discard = true;
        s_state = RLP_CAT_LOADING;
        snprintf(s_msg, sizeof(s_msg), "Loading...");
        xSemaphoreGive(s_lock);
        free_cat_job(dropped);
        return ESP_OK;
    }
    s_running = true;
    s_discard = false;
    s_state = RLP_CAT_LOADING;
    snprintf(s_msg, sizeof(s_msg), "Loading...");
    xSemaphoreGive(s_lock);

    if (xTaskCreate(cat_task, "app_cat", RLP_CAT_TASK_STK, j, 4, NULL) != pdPASS) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        cat_job_t *dropped = s_next_job;
        s_next_job = NULL;
        s_running = false;
        s_discard = false;
        s_state = RLP_CAT_FAILED;
        snprintf(s_msg, sizeof(s_msg), "Task start err");
        xSemaphoreGive(s_lock);
        free_cat_job(dropped);
        free_cat_job(j);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t rlp_cat_load_list(const char *query, rlp_cat_order_t order, uint8_t page) {
    if (page == 0) page = 1;
#if RLP_HAS_APP_FIX
    if (order == RLP_CAT_PICKS && !RLP_BOARD_TUNED) order = RLP_CAT_BY_DOWNLOADS;
    if (order == RLP_CAT_PICKS) {
        rlp_cat_l_item_t *buf = (rlp_cat_l_item_t *)calloc(RLP_CAT_PAGE_ITEMS, sizeof(*buf));
        if (!buf) return ESP_ERR_NO_MEM;
        uint16_t total = 0U;
        size_t skip = (size_t)(page - 1U) * RLP_CAT_PAGE_ITEMS;
        size_t n = rlp_cat_picks(query, buf, skip, RLP_CAT_PAGE_ITEMS, &total);
        rlp_cat_item_t *out = (rlp_cat_item_t *)calloc(n ? n : 1U, sizeof(*out));
        if (!out) {
            free(buf);
            return ESP_ERR_NO_MEM;
        }
        for (size_t i = 0U; i < n; ++i) {
            memcpy(out[i].fid, buf[i].fid, sizeof(out[i].fid));
            memcpy(out[i].name, buf[i].name, sizeof(out[i].name));
            memcpy(out[i].author, buf[i].author, sizeof(out[i].author));
        }
        free(buf);

        ensure_lock();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        cat_job_t *dropped = s_next_job;
        s_next_job = NULL;
        if (s_running) s_discard = true;
        free(s_items);
        s_items = out;
        s_item_count = n;
        s_total = total;
        s_state = RLP_CAT_READY;
        s_msg[0] = '\0';
        xSemaphoreGive(s_lock);
        free_cat_job(dropped);
        return ESP_OK;
    }
#endif
    if (!rlp_net_is_connected()) return ESP_ERR_INVALID_STATE;
    const unsigned srv_page = (page - 1U) / RLP_CAT_PER_SRV + 1U;
    const unsigned skip = ((page - 1U) % RLP_CAT_PER_SRV) * RLP_CAT_PAGE_ITEMS;
    const char *ord = (order == RLP_CAT_BY_NAME) ? "name"
                    : (order == RLP_CAT_BY_DATE) ? "date" : "downloads";

    char enc_q[128] = {0};
    if (query && query[0]) {
        if (!rlp_cat_url_encode(query, enc_q, sizeof(enc_q))) return ESP_ERR_INVALID_SIZE;
    }

    cat_job_t *j = (cat_job_t *)calloc(1, sizeof(*j));
    if (!j) return ESP_ERR_NO_MEM;
    j->items = (rlp_cat_l_item_t *)calloc(RLP_CAT_PAGE_ITEMS, sizeof(*j->items));
    if (!j->items) {
        free(j);
        return ESP_ERR_NO_MEM;
    }
    j->is_versions = false;
    int n;
    if (enc_q[0]) {
        n = snprintf(j->url, sizeof(j->url),
                     "%s?category=%s&order_by=%s&page=%u&q=%s",
                     RLP_CAT_API_BASE, g_board.catalog, ord, srv_page, enc_q);
    } else {
        n = snprintf(j->url, sizeof(j->url),
                     "%s?category=%s&order_by=%s&page=%u",
                     RLP_CAT_API_BASE, g_board.catalog, ord, srv_page);
    }
    if (n <= 0 || (size_t)n >= sizeof(j->url)) {
        free(j->items);
        free(j);
        return ESP_ERR_INVALID_SIZE;
    }
    rlp_cat_parser_init_list(&j->parser, j->items, RLP_CAT_PAGE_ITEMS, skip);
    return start_cat_job(j);
}

esp_err_t rlp_cat_load_versions(const char *fid) {
    if (!fid || !fid[0]) return ESP_ERR_INVALID_ARG;
#if RLP_HAS_APP_FIX
    rlp_cat_l_version_t lv;
    if (RLP_BOARD_TUNED && rlp_cat_direct_version(fid, &lv)) {
        rlp_cat_version_t *out = (rlp_cat_version_t *)calloc(1U, sizeof(*out));
        if (!out) return ESP_ERR_NO_MEM;
        memcpy(out->version, lv.version, sizeof(out->version));
        memcpy(out->date, lv.date, sizeof(out->date));
        memcpy(out->url, lv.url, sizeof(out->url));
        out->file_size = lv.file_size;
        out->app_size = lv.app_size;
        out->data_size = lv.data_size;

        ensure_lock();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        cat_job_t *dropped = s_next_job;
        s_next_job = NULL;
        if (s_running) s_discard = true;
        free(s_versions);
        s_versions = out;
        s_ver_count = 1U;
        s_state = RLP_CAT_READY;
        s_msg[0] = '\0';
        xSemaphoreGive(s_lock);
        free_cat_job(dropped);
        return ESP_OK;
    }
#endif
    if (!rlp_net_is_connected()) return ESP_ERR_INVALID_STATE;

    char enc_fid[128];
    if (!rlp_cat_url_encode(fid, enc_fid, sizeof(enc_fid))) return ESP_ERR_INVALID_SIZE;

    cat_job_t *j = (cat_job_t *)calloc(1, sizeof(*j));
    if (!j) return ESP_ERR_NO_MEM;
    j->versions = (rlp_cat_l_version_t *)calloc(RLP_CAT_MAX_VERSIONS, sizeof(*j->versions));
    if (!j->versions) {
        free(j);
        return ESP_ERR_NO_MEM;
    }
    j->is_versions = true;
    snprintf(j->fid, sizeof(j->fid), "%.39s", fid);
    int n = snprintf(j->url, sizeof(j->url), "%s?fid=%s", RLP_CAT_API_BASE, enc_fid);
    if (n <= 0 || (size_t)n >= sizeof(j->url)) {
        free(j->versions);
        free(j);
        return ESP_ERR_INVALID_SIZE;
    }
    rlp_cat_parser_init_versions(&j->parser, j->versions, RLP_CAT_MAX_VERSIONS);
    return start_cat_job(j);
}

typedef struct {
    rlp_cat_parser_t parser;
    bool           (*should_stop)(void *);
    char             url[192];
} fetch_t;

static bool fetch_data(void *user, const uint8_t *data, size_t len) {
    return rlp_cat_parser_feed(&((fetch_t *)user)->parser, data, len) == RLP_CAT_PARSE_OK;
}

static bool fetch_stop(void *user) { return ((fetch_t *)user)->should_stop(NULL); }

esp_err_t rlp_cat_fetch_versions(const char *fid, rlp_cat_l_version_t *out, size_t max, size_t *count,
                                 bool (*should_stop)(void *)) {
    *count = 0;
#if RLP_HAS_APP_FIX
    if (RLP_BOARD_TUNED && max > 0U && rlp_cat_direct_version(fid, out)) {
        *count = 1;
        return ESP_OK;
    }
#endif
    fetch_t *f = calloc(1, sizeof(*f));
    if (!f) return ESP_ERR_NO_MEM;
    char enc[128];
    int n = rlp_cat_url_encode(fid, enc, sizeof(enc)) ? snprintf(f->url, sizeof(f->url), "%s?fid=%s", RLP_CAT_API_BASE, enc) : 0;
    esp_err_t err = n > 0 && (size_t)n < sizeof(f->url) ? ESP_OK : ESP_ERR_INVALID_SIZE;
    if (err == ESP_OK) {
        rlp_cat_parser_init_versions(&f->parser, out, max);
        f->should_stop = should_stop;
        const rlp_http_stream_cfg_t cfg = {
            .url = f->url, .accept = "application/json", .timeout_ms = 15000, .buf_size = 2048, .max_retries = 1,
            .user = f, .on_data = fetch_data, .should_cancel = fetch_stop, .background = true,
        };
        rlp_http_stream_res_t res;
        err = rlp_http_stream_get(&cfg, &res);
        if (err == ESP_OK && rlp_cat_parser_finish(&f->parser) != RLP_CAT_PARSE_OK) err = ESP_ERR_INVALID_RESPONSE;
    }
    for (size_t i = 0; err == ESP_OK && i < f->parser.ver_count; ++i) {
        if (strncmp(out[i].url, "https://", 8) != 0) continue;
        if (*count != i) out[*count] = out[i];
        rlp_cat_swap_board(fid, out[*count].url, sizeof(out[*count].url));
        (*count)++;
    }
    free(f);
    return err;
}

rlp_cat_state_t rlp_cat_state(char *msg, size_t cap) {
    ensure_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    rlp_cat_state_t st = s_state;
    if (msg && cap > 0) snprintf(msg, cap, "%.63s", s_msg);
    xSemaphoreGive(s_lock);
    return st;
}

size_t rlp_cat_items(rlp_cat_item_t *out, size_t first, size_t max, uint16_t *total) {
    ensure_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (total) *total = s_total;
    size_t n = 0;
    if (out && max > 0 && s_items && first < s_item_count) {
        n = s_item_count - first;
        if (n > max) n = max;
        memcpy(out, s_items + first, n * sizeof(*out));
    }
    xSemaphoreGive(s_lock);
    return n;
}

size_t rlp_cat_versions(rlp_cat_version_t *out, size_t first, size_t max) {
    ensure_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t n = 0;
    if (out && max > 0 && s_versions && first < s_ver_count) {
        n = s_ver_count - first;
        if (n > max) n = max;
        memcpy(out, s_versions + first, n * sizeof(*out));
    }
    xSemaphoreGive(s_lock);
    return n;
}

void rlp_cat_release(void) {
    ensure_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cat_job_t *dropped = s_next_job;
    s_next_job = NULL;
    if (s_running) s_discard = true;
    free(s_items);
    s_items = NULL;
    s_item_count = 0;
    s_total = 0;
    free(s_versions);
    s_versions = NULL;
    s_ver_count = 0;
    s_state = RLP_CAT_IDLE;
    s_msg[0] = '\0';
    xSemaphoreGive(s_lock);
    free_cat_job(dropped);
}
