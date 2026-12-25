#include "github_manager/github_manager.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "app_manager/app_download.h"
#include "app_manager/app_install.h"
#include "app_manager/app_space.h"
#include "board.h"
#include "diagnostics_manager/plain_code.h"
#include "cJSON.h"
#include "configuration_manager/configuration_manager.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hardware_manager/hardware_manager.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/sha256.h"
#include "mbedtls/platform_util.h"
#include "network_manager/http_stream.h"
#include "network_manager/network_manager.h"
#include "rlp_brand.h"
#include "rlp_version.h"
#include "storage_manager/launcher_backup.h"
#include "storage_manager/storage_manager.h"
#include "update_manager/crypto_verify.h"
#include "update_manager/manifest_logic.h"
#include "update_manager/ota_txn.h"
#include "update_manager/update_manager.h"
#include "update_manager/version_logic.h"

#define RLP_JSON_INIT_BYTES  4096
#define RLP_JSON_MAX_BYTES   (28 * 1024)

static SemaphoreHandle_t s_lock = NULL;
static SemaphoreHandle_t s_http_lock = NULL;
static rlp_gh_status_t   s_status;
static rlp_gh_release_t *s_releases = NULL; /* status.release_count of them */
static rlp_gh_release_t  s_pending_rel;
static volatile bool     s_cancel_dl = false;
static bool              s_sntp_started = false;
static rlp_gh_release_t  s_dl_target;

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
    size_t max_cap;
    bool   overflow;
    bool   oom;
    bool   expect_json;
    bool   bad_content_type;
    char   content_type[48];
    int    rl_rem;
    uint32_t rl_reset;
} http_text_ctx_t;

typedef struct {
    mbedtls_sha256_context sha;
    uint32_t expected_size;
    uint32_t written;
    bool     started;
    bool     failed;
    bool     cancelled;
    int      last_pct;
    char     err[48];
} http_ota_ctx_t;

#define RLP_DL_MAX_RETRIES 5

static bool is_safe_slug(const char *s) {
    if (!s || s[0] == '\0') return false;
    for (const char *p = s; *p; ++p) {
        if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_' && *p != '.') return false;
    }
    return true;
}

/* Refuse empty/invalid repo or the separate Arduino RLPhantom24 project. */
static bool is_repo_allowed(const rlp_config_t *cfg, const char **out_reason) {
    if (!cfg || !is_safe_slug(cfg->repo_owner) || !is_safe_slug(cfg->repo_name)) {
        if (out_reason) *out_reason = "Repo not configured";
        return false;
    }
    if (strcasecmp(cfg->repo_name, "RLPhantom24") == 0) {
        if (out_reason) *out_reason = "Blocked: RLPhantom24";
        return false;
    }
    return true;
}

static bool contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; ++p) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static void sha_prefix_hex(const uint8_t digest[32], char out[17]) {
    static const char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 8; ++i) {
        out[i * 2]     = kHex[(digest[i] >> 4) & 0x0F];
        out[i * 2 + 1] = kHex[digest[i] & 0x0F];
    }
    out[16] = '\0';
}

static bool ensure_sntp_time(uint32_t wait_ms) {
    s_sntp_started = true;
    return rlp_http_ensure_sntp(wait_ms);
}

static esp_err_t text_evt_cb(esp_http_client_event_t *evt) {
    http_text_ctx_t *ctx = (http_text_ctx_t *)evt->user_data;
    if (!ctx) return ESP_OK;
    if (evt->event_id == HTTP_EVENT_HEADER_SENT) {
        ctx->len = 0;
        if (ctx->buf) ctx->buf[0] = '\0';
        ctx->overflow = false;
        ctx->oom = false;
        ctx->bad_content_type = false;
        ctx->content_type[0] = '\0';
    } else if (evt->event_id == HTTP_EVENT_ON_HEADER && evt->header_key && evt->header_value) {
        if (strcasecmp(evt->header_key, "X-RateLimit-Remaining") == 0) {
            ctx->rl_rem = atoi(evt->header_value);
        } else if (strcasecmp(evt->header_key, "X-RateLimit-Reset") == 0) {
            ctx->rl_reset = (uint32_t)strtoul(evt->header_value, NULL, 10);
        } else if (strcasecmp(evt->header_key, "Content-Type") == 0) {
            snprintf(ctx->content_type, sizeof(ctx->content_type), "%s", evt->header_value);
            if (ctx->expect_json && contains_ci(evt->header_value, "text/html")) {
                ctx->bad_content_type = true;
            }
        }
    } else if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data && evt->data_len > 0) {
        if (esp_http_client_get_status_code(evt->client) != 200) return ESP_OK;
        if (ctx->bad_content_type) return ESP_FAIL;
        size_t need = ctx->len + (size_t)evt->data_len + 1;
        if (need > ctx->max_cap) {
            ctx->overflow = true;
            return ESP_FAIL;
        }
        if (need > ctx->cap) {
            size_t new_cap = ctx->cap ? ctx->cap : RLP_JSON_INIT_BYTES;
            while (new_cap < need) new_cap *= 2;
            if (new_cap > ctx->max_cap) new_cap = ctx->max_cap;
            char *nb = (char *)realloc(ctx->buf, new_cap);
            if (!nb) {
                ctx->oom = true;
                return ESP_FAIL;
            }
            ctx->buf = nb;
            ctx->cap = new_cap;
        }
        memcpy(ctx->buf + ctx->len, evt->data, (size_t)evt->data_len);
        ctx->len += (size_t)evt->data_len;
        ctx->buf[ctx->len] = '\0';
    }
    return ESP_OK;
}

static esp_err_t https_get_text(const char *url, http_text_ctx_t *ctx, int *out_status,
                                char *out_err, size_t err_len) {
    if (out_err && err_len > 0) out_err[0] = '\0';
    if (!rlp_net_is_connected()) {
        if (out_err) snprintf(out_err, err_len, "Offline");
        return ESP_ERR_INVALID_STATE;
    }
    if (!url || strncmp(url, "https://", 8) != 0) {
        if (out_err) snprintf(out_err, err_len, "Bad URL");
        return ESP_ERR_INVALID_ARG;
    }
    if (!ensure_sntp_time(15000)) {
        rlp_log_event(RLP_LOG_WARN, "gh", "SNTP time sync timeout (TLS requires valid clock)");
        if (out_err) snprintf(out_err, err_len, "SNTP tmo");
        return ESP_ERR_TIMEOUT;
    }

    char pat[128] = {0};
    bool has_pat = rlp_sec_get_github_token(pat, sizeof(pat));

    esp_err_t err = ESP_FAIL;
    int status = 0;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt > 0) {
            rlp_log_event(RLP_LOG_INFO, "gh", "Retrying transient HTTPS error (attempt 2/2)");
            vTaskDelay(pdMS_TO_TICKS(1000));
            if (!rlp_net_is_connected()) {
                err = ESP_ERR_INVALID_STATE;
                break;
            }
        }
        ctx->len = 0;
        if (ctx->buf) ctx->buf[0] = '\0';
        ctx->overflow = false;
        ctx->oom = false;
        ctx->bad_content_type = false;
        ctx->content_type[0] = '\0';
        ctx->rl_rem = -1;
        ctx->rl_reset = 0;

        esp_http_client_config_t cfg = {
            .url = url,
            .timeout_ms = 15000,
            .buffer_size = 2048,
            .buffer_size_tx = 2048,
            .disable_auto_redirect = false,
            .max_redirection_count = 5,
            .event_handler = text_evt_cb,
            .user_data = ctx,
            .crt_bundle_attach = esp_crt_bundle_attach,
        };
        rlp_http_turn_take();
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        if (!c) {
            rlp_http_turn_give();
            mbedtls_platform_zeroize(pat, sizeof(pat));
            if (out_err) snprintf(out_err, err_len, "HTTP init");
            return ESP_FAIL;
        }

        esp_http_client_set_header(c, "User-Agent", RLP_BRAND_NAME);
        esp_http_client_set_header(c, "Accept", "application/vnd.github+json");
        esp_http_client_set_header(c, "Accept-Encoding", "identity");
        if (has_pat) {
            char auth[144];
            snprintf(auth, sizeof(auth), "Bearer %s", pat);
            esp_http_client_set_header(c, "Authorization", auth);
            mbedtls_platform_zeroize(auth, sizeof(auth));
        }

        err = esp_http_client_perform(c);
        status = esp_http_client_get_status_code(c);
        esp_http_client_cleanup(c);
        rlp_http_turn_give();

        if (err == ESP_OK && status == 200 && !ctx->bad_content_type && !ctx->oom && !ctx->overflow) break;
        if (ctx->oom || ctx->overflow || ctx->bad_content_type) break;
        if (status >= 400 && status < 500) break; /* Never retry client errors or rate limits */
    }
    mbedtls_platform_zeroize(pat, sizeof(pat));
    if (out_status) *out_status = status;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.last_http_status = status;
    if (ctx->rl_rem >= 0) s_status.rate_limit_remaining = ctx->rl_rem;
    if (ctx->rl_reset > 0) s_status.rate_limit_reset = ctx->rl_reset;
    xSemaphoreGive(s_lock);

    if (status == 403 && ctx->rl_rem == 0) {
        rlp_log_event(RLP_LOG_WARN, "gh", "GitHub API rate limit exhausted!");
        if (out_err) snprintf(out_err, err_len, "Rate limit");
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (ctx->bad_content_type) {
        rlp_log_event(RLP_LOG_WARN, "gh", "Unexpected Content-Type: %.40s", ctx->content_type);
        if (out_err) snprintf(out_err, err_len, "Bad Content-Type");
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (ctx->oom) {
        if (out_err) snprintf(out_err, err_len, "No mem");
        return ESP_ERR_NO_MEM;
    }
    if (ctx->overflow) {
        if (out_err) snprintf(out_err, err_len, "Resp too big");
        return ESP_ERR_INVALID_SIZE;
    }
    if (err != ESP_OK || status != 200 || !ctx->buf) {
        size_t free_b = esp_get_free_heap_size();
        size_t max_b = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        rlp_log_event(RLP_LOG_WARN, "gh", "HTTPS err=%s http=%d heap=%lu max=%lu",
                      esp_err_to_name(err), status, (unsigned long)free_b, (unsigned long)max_b);
        if (out_err) {
            if (status > 0) snprintf(out_err, err_len, "HTTP %d", status);
            else snprintf(out_err, err_len, "%.20s", esp_err_to_name(err));
        }
        return (err != ESP_OK) ? err : ESP_FAIL;
    }
    return ESP_OK;
}

void rlp_gh_init(void) {
    memset(&s_status, 0, sizeof(s_status));
    memset(&s_pending_rel, 0, sizeof(s_pending_rel));
    s_status.rate_limit_remaining = -1;
    snprintf(s_status.status_msg, sizeof(s_status.status_msg), "Offline / idle");
    s_lock = xSemaphoreCreateMutex();
    s_http_lock = xSemaphoreCreateMutex();
}

void rlp_gh_get_status(rlp_gh_status_t *out) {
    if (!out) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_lock);
}

size_t rlp_gh_release_count(void) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t n = s_status.release_count;
    xSemaphoreGive(s_lock);
    return n;
}

bool rlp_gh_get_release(size_t idx, rlp_gh_release_t *out) {
    if (!out) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = idx < s_status.release_count;
    if (ok) *out = s_releases[idx];
    xSemaphoreGive(s_lock);
    return ok;
}

bool rlp_gh_get_pending_release(rlp_gh_release_t *out) {
    if (!out) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool avail = s_status.update_available;
    if (avail) *out = s_pending_rel;
    xSemaphoreGive(s_lock);
    return avail;
}

esp_err_t rlp_gh_test_connection(void) {
    const rlp_config_t *cfg = rlp_cfg_get();
    const char *repo_err = NULL;
    if (!is_repo_allowed(cfg, &repo_err)) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        snprintf(s_status.status_msg, sizeof(s_status.status_msg), "%s", repo_err);
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_http_lock || xSemaphoreTake(s_http_lock, pdMS_TO_TICKS(500)) != pdTRUE) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        snprintf(s_status.status_msg, sizeof(s_status.status_msg), "Busy...");
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }

    http_text_ctx_t ctx = { .max_cap = 16 * 1024, .expect_json = true, .rl_rem = -1 };
    char url[192], err_msg[32] = {0};
    snprintf(url, sizeof(url), "https://api.github.com/repos/%s/%s", cfg->repo_owner, cfg->repo_name);
    int status = 0;
    esp_err_t err = https_get_text(url, &ctx, &status, err_msg, sizeof(err_msg));

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (err == ESP_OK && ctx.buf) {
        cJSON *root = cJSON_Parse(ctx.buf);
        if (root) {
            cJSON *br = cJSON_GetObjectItem(root, "default_branch");
            if (cJSON_IsString(br)) {
                snprintf(s_status.default_branch, sizeof(s_status.default_branch), "%s", br->valuestring);
            }
            cJSON_Delete(root);
        }
        s_status.repo_reachable = true;
        snprintf(s_status.status_msg, sizeof(s_status.status_msg), "OK (RL:%d)", s_status.rate_limit_remaining);
        rlp_log_event(RLP_LOG_INFO, "gh", "Repo reachable: %s/%s (RL=%d, %uB)",
                      cfg->repo_owner, cfg->repo_name, s_status.rate_limit_remaining, (unsigned)ctx.len);
    } else {
        s_status.repo_reachable = false;
        snprintf(s_status.status_msg, sizeof(s_status.status_msg), "%s", err_msg[0] ? err_msg : "Fail");
        rlp_log_event(RLP_LOG_WARN, "gh", "Repo test failed: %s (HTTP %d)", err_msg[0] ? err_msg : "err", status);
    }
    xSemaphoreGive(s_lock);
    free(ctx.buf);
    xSemaphoreGive(s_http_lock);
    return err;
}

esp_err_t rlp_gh_fetch_releases(void) {
    const rlp_config_t *cfg = rlp_cfg_get();
    const char *repo_err = NULL;
    if (!is_repo_allowed(cfg, &repo_err)) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        snprintf(s_status.status_msg, sizeof(s_status.status_msg), "%s", repo_err);
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_http_lock || xSemaphoreTake(s_http_lock, pdMS_TO_TICKS(500)) != pdTRUE) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Fetch 1 release per page so raw JSON + cJSON DOM stay comfortably under ESP32 DRAM limits. */
    /* Heap-allocate fetched[] (~4.7 KB) to keep worker task stacks well within limits. */
    rlp_gh_release_t *fetched = (rlp_gh_release_t *)calloc(RLP_GH_MAX_RELEASES, sizeof(rlp_gh_release_t));
    if (!fetched) {
        xSemaphoreGive(s_http_lock);
        return ESP_ERR_NO_MEM;
    }
    size_t count = 0;
    esp_err_t last_err = ESP_OK;
    int last_status = 0;
    char err_msg[32] = {0};

    for (int page = 1; page <= 4 && count < RLP_GH_MAX_RELEASES; ++page) {
        http_text_ctx_t ctx = { .max_cap = RLP_JSON_MAX_BYTES, .expect_json = true, .rl_rem = -1 };
        char url[220];
        snprintf(url, sizeof(url), "https://api.github.com/repos/%s/%s/releases?per_page=1&page=%d",
                 cfg->repo_owner, cfg->repo_name, page);
        esp_err_t err = https_get_text(url, &ctx, &last_status, err_msg, sizeof(err_msg));
        if (err != ESP_OK || !ctx.buf) {
            free(ctx.buf);
            last_err = err;
            break;
        }
        cJSON *arr = cJSON_Parse(ctx.buf);
        free(ctx.buf);
        if (!cJSON_IsArray(arr) || cJSON_GetArraySize(arr) == 0) {
            if (arr) cJSON_Delete(arr);
            break;
        }

        cJSON *it = cJSON_GetArrayItem(arr, 0);
        if (cJSON_IsObject(it)) {
            rlp_gh_release_t *r = &fetched[count];
            memset(r, 0, sizeof(*r));
            cJSON *tag  = cJSON_GetObjectItem(it, "tag_name");
            cJSON *name = cJSON_GetObjectItem(it, "name");
            cJSON *body = cJSON_GetObjectItem(it, "body");
            cJSON *pre  = cJSON_GetObjectItem(it, "prerelease");
            if (cJSON_IsString(tag))  snprintf(r->tag, sizeof(r->tag), "%s", tag->valuestring);
            if (cJSON_IsString(name)) snprintf(r->name, sizeof(r->name), "%s", name->valuestring);
            if (cJSON_IsString(body)) snprintf(r->notes, sizeof(r->notes), "%s", body->valuestring);
            r->prerelease = cJSON_IsTrue(pre);

            cJSON *assets = cJSON_GetObjectItem(it, "assets");
            if (cJSON_IsArray(assets)) {
                int na = cJSON_GetArraySize(assets);
                for (int j = 0; j < na; ++j) {
                    cJSON *a = cJSON_GetArrayItem(assets, j);
                    cJSON *an = cJSON_GetObjectItem(a, "name");
                    cJSON *au = cJSON_GetObjectItem(a, "browser_download_url");
                    cJSON *as = cJSON_GetObjectItem(a, "size");
                    if (!cJSON_IsString(an) || !cJSON_IsString(au)) continue;
                    if (RLP_UPDATE_NAME[0] != '\0') {
                        const size_t nl = strlen(RLP_UPDATE_NAME);
                        if (strncmp(an->valuestring, RLP_UPDATE_NAME, nl) != 0) continue;
                        const char *kind = an->valuestring + nl;
                        if (strcmp(kind, ".json") == 0) {
                            snprintf(r->manifest_url, sizeof(r->manifest_url), "%s", au->valuestring);
                        } else if (strcmp(kind, ".fwsig") == 0) {
                            snprintf(r->sig_name, sizeof(r->sig_name), "%s", an->valuestring);
                            snprintf(r->sig_url, sizeof(r->sig_url), "%s", au->valuestring);
                        } else if (strcmp(kind, ".fw") == 0) {
                            snprintf(r->asset_name, sizeof(r->asset_name), "%s", an->valuestring);
                            snprintf(r->asset_url, sizeof(r->asset_url), "%s", au->valuestring);
                            r->asset_size = cJSON_IsNumber(as) ? (uint32_t)as->valuedouble : 0;
                        }
                    } else if (strcmp(an->valuestring, "manifest.json") == 0) {
                        snprintf(r->manifest_url, sizeof(r->manifest_url), "%s", au->valuestring);
                    } else if (strstr(an->valuestring, ".sig")) {
                        if (r->sig_url[0] == '\0' || strstr(an->valuestring, "core") ||
                            strstr(an->valuestring, RLP_BRAND_PROJECT) ||
                            strstr(an->valuestring, RLP_BRAND_PROJECT_V1)) {
                            snprintf(r->sig_name, sizeof(r->sig_name), "%s", an->valuestring);
                            snprintf(r->sig_url, sizeof(r->sig_url), "%s", au->valuestring);
                        }
                    } else if (strstr(an->valuestring, ".bin") && !strstr(an->valuestring, "Merged")) {
                        if (r->asset_url[0] == '\0' || strstr(an->valuestring, "core") ||
                            strstr(an->valuestring, RLP_BRAND_PROJECT) ||
                            strstr(an->valuestring, RLP_BRAND_PROJECT_V1)) {
                            snprintf(r->asset_name, sizeof(r->asset_name), "%s", an->valuestring);
                            snprintf(r->asset_url, sizeof(r->asset_url), "%s", au->valuestring);
                            r->asset_size = cJSON_IsNumber(as) ? (uint32_t)as->valuedouble : 0;
                        }
                    }
                }
            }
            if (RLP_UPDATE_NAME[0] != '\0' && r->asset_url[0] == '\0') continue; /* Nothing for this kind of board */
            count++;
        }
        cJSON_Delete(arr);
    }

    xSemaphoreGive(s_http_lock);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (count > 0 || last_err == ESP_OK) {
        s_status.release_count = count;
        free(s_releases);
        s_releases = NULL;
        if (count > 0) {
            rlp_gh_release_t *fit = realloc(fetched, count * sizeof(rlp_gh_release_t));
            s_releases = fit ? fit : fetched;
            fetched = NULL;
        }
        s_status.repo_reachable = true;
        snprintf(s_status.status_msg, sizeof(s_status.status_msg), "%u releases", (unsigned)count);
        xSemaphoreGive(s_lock);
        free(fetched);
        rlp_log_event(RLP_LOG_INFO, "gh", "Fetched %u releases", (unsigned)count);
        return ESP_OK;
    }
    snprintf(s_status.status_msg, sizeof(s_status.status_msg), "%s", err_msg[0] ? err_msg : "Rel fail");
    xSemaphoreGive(s_lock);
    free(fetched);
    rlp_log_event(RLP_LOG_WARN, "gh", "Releases fetch failed: %s (HTTP %d)", err_msg[0] ? err_msg : "err", last_status);
    return (last_err != ESP_OK) ? last_err : ESP_FAIL;
}

esp_err_t rlp_gh_check_for_updates(bool manual) {
    esp_err_t err = rlp_gh_fetch_releases();
    if (err != ESP_OK) return err;

    const rlp_config_t  *cfg = rlp_cfg_get();
    const rlp_fw_meta_t *cur = rlp_update_get_meta();
    rlp_semver_t cur_v = {0};
    rlp_semver_parse(cur->version, &cur_v);
    bool want_stable = (strcmp(cfg->release_channel, "stable") == 0);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.update_available = false;
    for (size_t i = 0; i < s_status.release_count; ++i) {
        const rlp_gh_release_t *r = &s_releases[i];
        if (want_stable && r->prerelease) continue;
        rlp_semver_t rv = {0};
        if (!rlp_semver_parse(r->tag, &rv)) continue;
        if (rlp_semver_compare(&rv, &cur_v) > 0) {
            s_pending_rel = *r;
            s_status.update_available = true;
            snprintf(s_status.available_tag, sizeof(s_status.available_tag), "%.31s", r->tag);
            bool declined = (strcmp(cfg->declined_version, r->tag) == 0);
            s_status.prompt_pending = (manual || !declined);
            snprintf(s_status.status_msg, sizeof(s_status.status_msg), "Update %.31s", r->tag);
            rlp_log_event(RLP_LOG_INFO, "upd", "Update discovered: %s (prompt=%d)", r->tag, s_status.prompt_pending);
            break;
        }
    }
    if (!s_status.update_available) {
        s_status.prompt_pending = false;
        snprintf(s_status.status_msg, sizeof(s_status.status_msg), "Up to date");
    }
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

void rlp_gh_remind_later(void) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.prompt_pending = false;
    snprintf(s_status.status_msg, sizeof(s_status.status_msg), "Update deferred");
    xSemaphoreGive(s_lock);
    rlp_log_event(RLP_LOG_INFO, "upd", "User deferred update notification");
}

void rlp_gh_decline_update(void) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    char tag[32];
    snprintf(tag, sizeof(tag), "%s", s_status.available_tag);
    s_status.prompt_pending = false;
    snprintf(s_status.status_msg, sizeof(s_status.status_msg), "Declined %s", tag);
    xSemaphoreGive(s_lock);

    snprintf(rlp_cfg_get()->declined_version, sizeof(rlp_cfg_get()->declined_version), "%s", tag);
    rlp_cfg_save();
    rlp_log_event(RLP_LOG_INFO, "upd", "User declined update %s", tag);
}

static bool dl_ota_data_cb(void *user, const uint8_t *data, size_t len) {
    http_ota_ctx_t *ctx = (http_ota_ctx_t *)user;
    if (!ctx || ctx->failed) return false;
    if (s_cancel_dl) {
        ctx->cancelled = true;
        ctx->failed = true;
        snprintf(ctx->err, sizeof(ctx->err), "Cancelled by user");
        return false;
    }
    if ((uint32_t)len > ctx->expected_size - ctx->written) {
        ctx->failed = true;
        snprintf(ctx->err, sizeof(ctx->err), "File larger than manifest");
        return false;
    }
    if (!ctx->started) {
        if (rlp_space_supported()) {
            esp_err_t re = rlp_space_reset();
            if (re != ESP_OK) {
                ctx->failed = true;
                snprintf(ctx->err, sizeof(ctx->err), "Space reset failed");
                return false;
            }
        }
        if (rlp_update_stage_begin(ctx->expected_size) != ESP_OK) {
            ctx->failed = true;
            snprintf(ctx->err, sizeof(ctx->err), "Stage begin failed");
            return false;
        }
        ctx->started = true;
    }
    if (rlp_update_stage_write(data, (uint32_t)len) != ESP_OK) {
        ctx->failed = true;
        snprintf(ctx->err, sizeof(ctx->err), "Flash write failed");
        return false;
    }
    mbedtls_sha256_update(&ctx->sha, data, len);
    ctx->written += (uint32_t)len;
    if (ctx->expected_size > 0) {
        int pct = (int)(((uint64_t)ctx->written * 100ULL) / ctx->expected_size);
        if (pct > 100) pct = 100;
        if (pct != ctx->last_pct) {
            if (pct / 10 != ctx->last_pct / 10) {
                rlp_log_event(RLP_LOG_INFO, "gh", "Download %d%%", pct);
            }
            ctx->last_pct = pct;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_status.download_pct = (uint8_t)pct;
            xSemaphoreGive(s_lock);
        }
    }
    return true;
}

static bool dl_should_cancel(void *user) {
    (void)user;
    return s_cancel_dl;
}

static void gh_async_task(void *arg) {
    int op = (int)(uintptr_t)arg;
    if (op == 1) rlp_gh_test_connection();
    else if (op == 2) rlp_gh_fetch_releases();
    else if (op == 3) rlp_gh_check_for_updates(true);
    else if (op == 4) rlp_gh_check_for_updates(false);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.busy = false;
    xSemaphoreGive(s_lock);
    vTaskDelete(NULL);
}

bool rlp_gh_trigger_async(int op) {
    if (!s_lock || !rlp_net_is_connected()) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_status.busy || s_status.downloading) {
        xSemaphoreGive(s_lock);
        return false;
    }
    s_status.busy = true;
    snprintf(s_status.status_msg, sizeof(s_status.status_msg), "Working...");
    xSemaphoreGive(s_lock);
    if (xTaskCreate(gh_async_task, "gh_ui_op", 10240, (void *)(uintptr_t)op, 4, NULL) != pdPASS) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.busy = false;
        xSemaphoreGive(s_lock);
        return false;
    }
    return true;
}

static void abort_download(bool abort_stage, uint32_t bytes_written, const char *sha_pref,
                           const char *key_id, const char *txn_sig_status, const char *txn_err,
                           const char *hist_line, const char *man_status, const char *sig_status,
                           const char *ui_msg) {
    if (abort_stage) rlp_update_stage_abort();
    rlp_txn_update_state(RLP_TXN_ABORTED, bytes_written, sha_pref, key_id, txn_sig_status, txn_err);
    if (hist_line) rlp_update_record_history(hist_line);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.downloading = false;
    if (man_status) snprintf(s_status.last_manifest_status, sizeof(s_status.last_manifest_status), "%s", man_status);
    if (sig_status) snprintf(s_status.last_sig_status, sizeof(s_status.last_sig_status), "%s", sig_status);
    if (ui_msg) snprintf(s_status.status_msg, sizeof(s_status.status_msg), "%s", ui_msg);
    xSemaphoreGive(s_lock);
    rlp_update_release_op(RLP_FLASH_OP_GH_OTA);
}

static void log_heap(const char *when) {
    rlp_log_event(RLP_LOG_INFO, "gh", "Heap %s: free=%lu largest=%lu min=%lu", when,
                  (unsigned long)esp_get_free_heap_size(),
                  (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                  (unsigned long)esp_get_minimum_free_heap_size());
}

static esp_err_t fetch_image(const char *url, http_ota_ctx_t *ctx, int *out_status) {
    rlp_http_stream_cfg_t cfg = {
        .url = url,
        .timeout_ms = 30000,
        .buf_size = 4096,
        .max_retries = RLP_DL_MAX_RETRIES,
        .expected_size = ctx->expected_size,
        .user = ctx,
        .on_data = dl_ota_data_cb,
        .should_cancel = dl_should_cancel,
    };
    rlp_http_stream_res_t res;
    esp_err_t err = rlp_http_stream_get(&cfg, &res);
    if (out_status) *out_status = res.last_status;
    if (res.cancelled && !ctx->err[0]) {
        ctx->cancelled = true;
        snprintf(ctx->err, sizeof(ctx->err), "Cancelled by user");
    } else if (err != ESP_OK && !ctx->err[0] && res.err[0]) {
        snprintf(ctx->err, sizeof(ctx->err), "%s", res.err);
    }
    return err;
}

static bool s_dl_no_key_ok; /* The user agreed to an update that no key can check */

static void download_task(void *arg) {
    (void)arg;
    s_cancel_dl = false;
    rlp_dl_suspend();
    char logline[144];
    char ui_msg[64];
    bool has_key = rlp_crypto_has_pubkey();
    rlp_key_info_t ki;
    rlp_crypto_get_key_info(&ki);
    const rlp_ota_status_t *ota = rlp_update_get_status();
    const rlp_hw_info_t    *hw  = rlp_hw_get_info();
    const rlp_fw_meta_t    *cur = rlp_update_get_meta();
    const rlp_config_t     *rcfg = rlp_cfg_get();

    rlp_txn_begin(s_dl_target.tag, cur->version, ota->alt_slot, ota->active_slot, s_dl_target.asset_size);

    /* Fail-closed preconditions BEFORE any network or flash work */
    if (!has_key && !s_dl_no_key_ok) {
        const char *st = rlp_sig_status_str(RLP_SIG_NO_PUBKEY);
        snprintf(logline, sizeof(logline), "ABORT %s %s", s_dl_target.tag, st);
        abort_download(false, 0, NULL, ki.key_id, st, "No trusted key", logline, NULL, st, "No trusted key");
        vTaskDelete(NULL);
        return;
    }
    if (ki.revoked) {
        const char *st = rlp_sig_status_str(RLP_SIG_REVOKED_KEY);
        snprintf(logline, sizeof(logline), "ABORT %s %s", s_dl_target.tag, st);
        abort_download(false, 0, NULL, ki.key_id, st, "Key revoked", logline, NULL, st, "Key revoked");
        vTaskDelete(NULL);
        return;
    }
    if (s_dl_target.manifest_url[0] == '\0') {
        snprintf(logline, sizeof(logline), "ABORT %s MAN_MISSING", s_dl_target.tag);
        abort_download(false, 0, NULL, ki.key_id, NULL, "Manifest required", logline, "MISSING", NULL, "No manifest");
        vTaskDelete(NULL);
        return;
    }
    if (has_key && s_dl_target.sig_url[0] == '\0') {
        snprintf(logline, sizeof(logline), "ABORT %s SIG_MISSING", s_dl_target.tag);
        abort_download(false, 0, NULL, ki.key_id, "MISSING", "Missing .sig asset", logline, NULL, "MISSING", "Missing .sig");
        vTaskDelete(NULL);
        return;
    }

    /* Step 1: Retrieve & validate manifest.json BEFORE touching flash */
    rlp_manifest_t man;
    memset(&man, 0, sizeof(man));
    {
        http_text_ctx_t mctx = { .max_cap = 8192, .expect_json = true, .rl_rem = -1 };
        int mstat = 0;
        char merr[32] = {0};
        esp_err_t me = https_get_text(s_dl_target.manifest_url, &mctx, &mstat, merr, sizeof(merr));
        if (me == ESP_OK && mctx.buf && rlp_manifest_parse_json(mctx.buf, &man)) {
            rlp_manifest_result_t mr = rlp_manifest_validate(
                &man, cur, hw->hw_id, hw->chip_revision,
                RLP_BOOTLOADER_MAJOR, ota->max_launcher_bytes, rcfg->release_channel);
            free(mctx.buf);
            if (mr != RLP_MAN_OK) {
                const char *ms = rlp_manifest_result_str(mr);
                snprintf(logline, sizeof(logline), "ABORT %s MAN:%s", s_dl_target.tag, ms);
                char words[32];
                snprintf(ui_msg, sizeof(ui_msg), "Manifest: %s", rlp_plain_code(words, sizeof(words), ms, true));
                abort_download(false, 0, NULL, ki.key_id, NULL, ms, logline, ms, NULL, ui_msg);
                vTaskDelete(NULL);
                return;
            }
            xSemaphoreTake(s_lock, portMAX_DELAY);
            snprintf(s_status.last_manifest_status, sizeof(s_status.last_manifest_status), "VALID");
            xSemaphoreGive(s_lock);
        } else {
            free(mctx.buf);
            snprintf(logline, sizeof(logline), "ABORT %s MAN_FETCH:%s", s_dl_target.tag, merr[0] ? merr : "bad");
            abort_download(false, 0, NULL, ki.key_id, NULL, merr[0] ? merr : "Manifest fetch/parse fail",
                           logline, "FETCH_FAIL", NULL, "Manifest fail");
            vTaskDelete(NULL);
            return;
        }
    }

    uint32_t expected_sz = man.binary_size;
    if (ota->max_launcher_bytes > 0 && expected_sz > ota->max_launcher_bytes) {
        abort_download(false, 0, NULL, ki.key_id, NULL, "Binary exceeds launcher slot",
                       "ABORT binary exceeds launcher slot", NULL, NULL, "Too large!");
        vTaskDelete(NULL);
        return;
    }

    /* Step 2: Retrieve detached ECDSA P-256 .sig asset BEFORE flashing */
    uint8_t sig_buf[256];
    size_t sig_len = 0;
    if (has_key) {
        http_text_ctx_t sctx = { .max_cap = sizeof(sig_buf), .expect_json = false, .rl_rem = -1 };
        int sstat = 0;
        char serr[32] = {0};
        esp_err_t se = https_get_text(s_dl_target.sig_url, &sctx, &sstat, serr, sizeof(serr));
        if (se != ESP_OK || !sctx.buf || sctx.len == 0 || sctx.len > sizeof(sig_buf)) {
            free(sctx.buf);
            snprintf(logline, sizeof(logline), "ABORT %s SIG_FETCH:%s", s_dl_target.tag, serr[0] ? serr : "err");
            abort_download(false, 0, NULL, ki.key_id, "FETCH_FAIL", serr[0] ? serr : "Sig fetch err",
                           logline, NULL, "FETCH_FAIL", "Sig fetch err");
            vTaskDelete(NULL);
            return;
        }
        memcpy(sig_buf, sctx.buf, sctx.len);
        sig_len = sctx.len;
        free(sctx.buf);
    }

    /* The update is staged in the app space, so the installed app and its data go away. */
    esp_err_t oe = rlp_inst_save_old_data();
    if (oe != ESP_OK && oe != ESP_ERR_NOT_FOUND) {
        snprintf(logline, sizeof(logline), "ABORT %s DATA_BACKUP", s_dl_target.tag);
        abort_download(false, 0, NULL, ki.key_id, NULL, "App data not saved", logline, NULL, NULL, "App data not saved");
        vTaskDelete(NULL);
        return;
    }

    if (rlp_inst_keep_app() != ESP_OK) {
        snprintf(logline, sizeof(logline), "ABORT %s APP_COPY", s_dl_target.tag);
        abort_download(false, 0, NULL, ki.key_id, NULL, "App not saved", logline, NULL, NULL, "App not saved: card full?");
        vTaskDelete(NULL);
        return;
    }

    /* Step 3: Stream firmware to inactive OTA slot while hashing SHA-256 */
    rlp_txn_update_state(RLP_TXN_DOWNLOADING, 0, NULL, ki.key_id, NULL, NULL);
    http_ota_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.expected_size = expected_sz;
    ctx.last_pct = -1;
    mbedtls_sha256_init(&ctx.sha);
    mbedtls_sha256_starts(&ctx.sha, 0);

    int status = 0;
    log_heap("before download");
    esp_err_t err = fetch_image(s_dl_target.asset_url, &ctx, &status);
    log_heap("after download");

    uint8_t digest[32] = {0};
    mbedtls_sha256_finish(&ctx.sha, digest);
    mbedtls_sha256_free(&ctx.sha);
    char sha_pref[17];
    sha_prefix_hex(digest, sha_pref);

    if (err != ESP_OK || ctx.failed || !ctx.started) {
        const char *why = ctx.err[0] ? ctx.err
                        : (status >= 400) ? "Server error"
                        : "Connection lost";
        snprintf(logline, sizeof(logline), "FAIL %s at %lu/%lu KB: %s",
                 s_dl_target.tag, (unsigned long)(ctx.written / 1024),
                 (unsigned long)(ctx.expected_size / 1024), why);
        rlp_log_event(RLP_LOG_WARN, "gh", "OTA dl fail %s: HTTP=%d err=%s %s",
                      s_dl_target.tag, status, esp_err_to_name(err), ctx.err);
        abort_download(true, ctx.written, sha_pref, ki.key_id, NULL, why, logline, NULL, NULL, why);
        vTaskDelete(NULL);
        return;
    }

    /* Step 4: Binary download completed — transition to DOWNLOADED before hash/sig gates */
    rlp_txn_update_state(RLP_TXN_DOWNLOADED, ctx.written, sha_pref, ki.key_id, NULL, NULL);

    /* Verify exact SHA-256 against manifest.json */
    if (!rlp_manifest_digest_matches(&man, digest)) {
        snprintf(logline, sizeof(logline), "ABORT %s SHA256_MISMATCH", s_dl_target.tag);
        abort_download(true, ctx.written, sha_pref, ki.key_id, "SHA_MISMATCH", "SHA-256 mismatch",
                       logline, "SHA_MISMATCH", NULL, "SHA mismatch!");
        vTaskDelete(NULL);
        return;
    }
    rlp_txn_update_state(RLP_TXN_HASH_VERIFIED, ctx.written, sha_pref, ki.key_id, NULL, NULL);

    /* Step 5: Verify ECDSA P-256 authenticity (checksum alone is NOT authenticity) */
    rlp_sig_status_t sig_st = rlp_crypto_verify_ecdsa(digest, sig_buf, sig_len);
    const char *sig_str = rlp_sig_status_str(sig_st);
    /* Without a key there is nothing to check against. The user was told so and agreed at the board.
     * With a key, or with one approved in the meantime, only a valid signature passes. */
    const bool unchecked = s_dl_no_key_ok && !has_key && sig_st == RLP_SIG_NO_PUBKEY;
    if (sig_st != RLP_SIG_VERIFIED && !unchecked) {
        const char *why = "Bad signature!";
        if (sig_st == RLP_SIG_NO_PUBKEY) why = "No trusted key";
        else if (sig_st == RLP_SIG_REVOKED_KEY) why = "Key revoked";
        else if (sig_st == RLP_SIG_ERROR) why = "Sig verify err";
        snprintf(logline, sizeof(logline), "ABORT %s %s", s_dl_target.tag, sig_str);
        abort_download(true, ctx.written, sha_pref, ki.key_id, sig_str, why, logline, NULL, sig_str, why);
        vTaskDelete(NULL);
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_status.last_sig_status, sizeof(s_status.last_sig_status), "%s", sig_str);
    xSemaphoreGive(s_lock);
    if (unchecked) rlp_log_event(RLP_LOG_WARN, "gh", "%s installs without a signature check", s_dl_target.tag);
    else rlp_txn_update_state(RLP_TXN_SIGNATURE_VERIFIED, ctx.written, sha_pref, ki.key_id, sig_str, NULL);
    rlp_txn_update_state(RLP_TXN_READY_TO_INSTALL, ctx.written, sha_pref, ki.key_id, sig_str, NULL);

    /* Step 6: Commit inactive slot using validated candidate metadata */
    rlp_fw_meta_t cand;
    memset(&cand, 0, sizeof(cand));
    snprintf(cand.version, sizeof(cand.version), "%s", man.version);
    cand.build_number = man.build_number;
    snprintf(cand.hw_id, sizeof(cand.hw_id), "%s", man.target_board);
    snprintf(cand.channel, sizeof(cand.channel), "%s", man.channel);
    cand.min_bootloader_major = man.min_bootloader_major;
    rlp_txn_update_state(RLP_TXN_INSTALLING, ctx.written, sha_pref, ki.key_id, sig_str, NULL);
    esp_err_t cerr = rlp_update_stage_commit(&cand);
    if (cerr != ESP_OK) {
        snprintf(logline, sizeof(logline), "COMMIT_ERR %s %s", s_dl_target.tag, esp_err_to_name(cerr));
        if (cerr == ESP_ERR_NOT_ALLOWED) snprintf(ui_msg, sizeof(ui_msg), "Turn the vault off first");
        else snprintf(ui_msg, sizeof(ui_msg), "Verify err: %s", esp_err_to_name(cerr));
        abort_download(false, ctx.written, sha_pref, ki.key_id, sig_str,
                       esp_err_to_name(cerr), logline, NULL, NULL, ui_msg);
        vTaskDelete(NULL);
        return;
    }

    rlp_txn_update_state(RLP_TXN_PENDING_VERIFY, ctx.written, sha_pref, ki.key_id, sig_str, NULL);
    snprintf(logline, sizeof(logline), "OK %s %luB man=OK sig=%s",
             s_dl_target.tag, (unsigned long)ctx.written, sig_str);
    rlp_update_record_history(logline);
    rlp_log_event(RLP_LOG_INFO, "upd", "Staged %s; rebooting into PENDING_VERIFY", s_dl_target.tag);
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
}

esp_err_t rlp_gh_start_download_install(const rlp_gh_release_t *rel, bool no_key_ok) {
    if (!rel || strncmp(rel->asset_url, "https://", 8) != 0) return ESP_ERR_INVALID_ARG;
    if (!no_key_ok && !rlp_crypto_has_pubkey()) return ESP_ERR_NOT_ALLOWED;
    const rlp_ota_status_t *ota = rlp_update_get_status();
    if (ota->home_layout && ota->running_in_ota1) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        snprintf(s_status.status_msg, sizeof(s_status.status_msg), "Update not finished");
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (!rlp_launcher_bkp_yield()) return ESP_ERR_INVALID_STATE;
    if (!rlp_update_claim_op(RLP_FLASH_OP_GH_OTA)) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_status.downloading) {
        xSemaphoreGive(s_lock);
        rlp_update_release_op(RLP_FLASH_OP_GH_OTA);
        return ESP_ERR_INVALID_STATE;
    }
    s_dl_target = *rel;
    s_dl_no_key_ok = no_key_ok;
    s_status.downloading = true;
    s_status.download_pct = 0;
    s_status.prompt_pending = false;
    snprintf(s_status.status_msg, sizeof(s_status.status_msg), "Downloading...");
    xSemaphoreGive(s_lock);

    BaseType_t ok = xTaskCreate(download_task, "gh_dl", 12288, NULL, 5, NULL);
    if (ok != pdPASS) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.downloading = false;
        snprintf(s_status.status_msg, sizeof(s_status.status_msg), "Task start err");
        xSemaphoreGive(s_lock);
        rlp_update_release_op(RLP_FLASH_OP_GH_OTA);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void rlp_gh_cancel_download(void) {
    s_cancel_dl = true;
}

static void auto_check_task(void *arg) {
    (void)arg;
    int64_t next_check_us = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        if (!rlp_net_is_connected()) continue;
        /* Kick off SNTP early so TLS calls from the UI don't stall waiting for clock sync. */
        if (!s_sntp_started) {
            ensure_sntp_time(0);
            next_check_us = esp_timer_get_time() + 20LL * 1000000LL;
            continue;
        }
        const rlp_config_t *cfg = rlp_cfg_get();
        if (!cfg->auto_check_updates || !is_repo_allowed(cfg, NULL) || s_status.downloading) continue;
        int64_t now = esp_timer_get_time();
        if (next_check_us == 0 || now >= next_check_us) {
            if (!rlp_gh_trigger_async(4)) continue; /* Busy: try again on the next pass */
            next_check_us = now + (int64_t)cfg->check_interval_min * 60LL * 1000000LL;
        }
    }
}

void rlp_gh_start_auto_checker(void) {
    /* Only schedules checks; the TLS work runs in a short-lived task with its own stack. */
    xTaskCreate(auto_check_task, "gh_auto", 3072, NULL, 3, NULL);
}
