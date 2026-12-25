#include "github_manager/find.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_manager/app_download.h"
#include "app_manager/app_download_logic.h"
#include "configuration_manager/configuration_manager.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/platform_util.h"
#include "network_manager/http_stream.h"
#include "network_manager/network_manager.h"

#define TASK_STACK 7168U
#define READ_MAX   (6U * 1024U * 1024U) /* GitHub's own limit for a list of files is 7 MB */

typedef struct {
    uint32_t          turn;
    char              url[320];
    char              repo[80];
    uint32_t          got;
    rlp_find_reader_t r;
} job_t;

static StaticSemaphore_t s_mem;
static SemaphoreHandle_t s_lock;
static volatile uint32_t s_turn; /* An answer of an older turn is thrown away */
static rlp_find_state_t  s_state;
static char              s_msg[56];
static rlp_find_repo_t  *s_repos;
static rlp_find_file_t  *s_files;
static uint16_t          s_count;
static bool              s_more;

static void lock(void) {
    if (!s_lock) s_lock = xSemaphoreCreateMutexStatic(&s_mem); /* Only the task of the screen comes first */
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void unlock(void) { xSemaphoreGive(s_lock); }

static void drop_lists(void) {
    free(s_repos);
    free(s_files);
    s_repos = NULL;
    s_files = NULL;
    s_count = 0;
    s_more = false;
}

static bool on_stop(void *user) { return ((job_t *)user)->turn != s_turn; }

static bool on_data(void *user, const uint8_t *d, size_t len) {
    job_t *j = user;
    j->got += (uint32_t)len;
    if (j->got > READ_MAX) return false;
    return rlp_find_feed(&j->r, d, len);
}

/* NULL: fine. Otherwise what to tell. */
static const char *ask(job_t *j, const char *bearer) {
    const rlp_http_stream_cfg_t cfg = {
        .url = j->url, .accept = "application/vnd.github+json", .auth_bearer = bearer, .timeout_ms = 15000,
        .buf_size = 2048, .user = j, .on_data = on_data, .should_cancel = on_stop,
    };
    rlp_http_stream_res_t res;
    j->got = 0;
    const esp_err_t err = rlp_http_stream_get(&cfg, &res);
    if (j->r.bad) return "GitHub gave an answer that cannot be read";
    if (err == ESP_OK || j->r.more || j->got > READ_MAX) return NULL;
    if (res.last_status == 403 || res.last_status == 429) return "GitHub's limit is reached. Try again later";
    if (res.last_status == 401) return "GitHub refuses the saved token";
    if (res.last_status == 404) return "No such project";
    if (res.last_status == 409) return NULL; /* An empty project */
    if (res.last_status == 422) return "GitHub cannot search for this";
    return "GitHub does not answer";
}

static void task(void *arg) {
    job_t *j = arg;
    const char *bad = NULL;
    char token[128] = { 0 };
    if (!rlp_http_ensure_sntp(15000)) bad = "No time from the internet";
    if (!bad) {
        const bool has = rlp_sec_get_github_token(token, sizeof(token)) && token[0];
        bad = ask(j, has ? token : NULL);
        if (!bad && j->r.what == RLP_FIND_READ_RELEASES && !j->r.more && !on_stop(j)) {
            snprintf(j->url, sizeof(j->url), "https://api.github.com/repos/%s/git/trees/HEAD?recursive=1", j->repo);
            rlp_find_start(&j->r, RLP_FIND_READ_TREE, j->r.kind);
            bad = ask(j, has ? token : NULL);
        }
        mbedtls_platform_zeroize(token, sizeof(token));
    }
    lock();
    if (j->turn == s_turn) {
        s_repos = j->r.repos;
        s_files = j->r.files;
        s_count = j->r.count;
        s_more = j->r.more || (j->r.what == RLP_FIND_READ_REPOS && j->r.count == j->r.max);
        /* Files that are there already are worth showing, whatever happened to the rest */
        s_state = bad && s_count == 0U ? RLP_FIND_FAILED : RLP_FIND_READY;
        snprintf(s_msg, sizeof(s_msg), "%s", bad ? bad : "");
        j->r.repos = NULL;
        j->r.files = NULL;
    }
    unlock();
    if (bad) rlp_log_event(RLP_LOG_WARN, "find", "%s", bad);
    free(j->r.repos);
    free(j->r.files);
    free(j);
    vTaskDelete(NULL);
}

static esp_err_t start(job_t *j) {
    if (!j) return ESP_ERR_NO_MEM;
    esp_err_t err = ESP_OK;
    if (j->r.what == RLP_FIND_READ_REPOS) {
        j->r.max = RLP_FIND_REPOS;
        j->r.repos = calloc(j->r.max, sizeof(*j->r.repos));
    } else {
        j->r.max = RLP_FIND_FILES;
        j->r.files = calloc(j->r.max, sizeof(*j->r.files));
        j->r.repo = j->repo;
    }
    if (!j->r.repos && !j->r.files) err = ESP_ERR_NO_MEM;
    lock();
    j->turn = ++s_turn;
    drop_lists();
    s_msg[0] = '\0';
    s_state = RLP_FIND_BUSY;
    unlock();
    if (err == ESP_OK && xTaskCreate(task, "find", TASK_STACK, j, 4, NULL) != pdPASS) err = ESP_ERR_NO_MEM;
    if (err != ESP_OK) {
        free(j->r.repos);
        free(j->r.files);
        free(j);
        s_state = RLP_FIND_FAILED;
        snprintf(s_msg, sizeof(s_msg), "Not enough memory");
    }
    return err;
}

esp_err_t rlp_find_projects(const char *words, rlp_find_kind_t kind, uint8_t page) {
    if (!rlp_net_is_connected()) return ESP_ERR_INVALID_STATE;
    job_t *j = calloc(1, sizeof(*j));
    if (j && !rlp_find_search_url(words, kind, page, j->url, sizeof(j->url))) {
        free(j);
        return ESP_ERR_INVALID_SIZE;
    }
    if (j) rlp_find_start(&j->r, RLP_FIND_READ_REPOS, kind);
    return start(j);
}

esp_err_t rlp_find_files(const char *repo, rlp_find_kind_t kind, uint16_t first) {
    if (!rlp_net_is_connected()) return ESP_ERR_INVALID_STATE;
    job_t *j = calloc(1, sizeof(*j));
    if (j) {
        snprintf(j->repo, sizeof(j->repo), "%s", repo);
        snprintf(j->url, sizeof(j->url), "https://api.github.com/repos/%s/releases?per_page=3", j->repo);
        rlp_find_start(&j->r, RLP_FIND_READ_RELEASES, kind);
        j->r.skip = first;
    }
    return start(j);
}

rlp_find_state_t rlp_find_state(char *msg, size_t cap) {
    lock();
    const rlp_find_state_t st = s_state;
    if (msg && cap > 0U) snprintf(msg, cap, "%s", s_msg);
    unlock();
    return st;
}

uint16_t rlp_find_count(bool *more) {
    lock();
    const uint16_t n = s_count;
    if (more) *more = s_more;
    unlock();
    return n;
}

bool rlp_find_get_project(uint16_t i, rlp_find_repo_t *out) {
    lock();
    const bool ok = s_repos && i < s_count;
    if (ok) *out = s_repos[i];
    unlock();
    return ok;
}

bool rlp_find_get_file(uint16_t i, rlp_find_file_t *out) {
    lock();
    const bool ok = s_files && i < s_count;
    if (ok) *out = s_files[i];
    unlock();
    return ok;
}

void rlp_find_release(void) {
    lock();
    ++s_turn;
    drop_lists();
    s_state = RLP_FIND_IDLE;
    s_msg[0] = '\0';
    unlock();
}

esp_err_t rlp_find_save(const char *url) {
    char name[RLP_DLL_FILE_MAX + 1U];
    if (strncmp(url, "https://", 8) != 0 || !rlp_find_card_name(url, name, sizeof(name))) return ESP_ERR_INVALID_ARG;
    if (strlen(url) > RLP_INST_URL_MAX) return ESP_ERR_INVALID_SIZE;
    if (!rlp_find_fits(name, RLP_FIND_APP)) return rlp_dl_add_other(url, name);
    rlp_inst_origin_t from;
    memset(&from, 0, sizeof(from));
    size_t n = strlen(name) - 4U; /* The card gets it as NAME.bin */
    if (n > RLP_INST_NAME_MAX) n = RLP_INST_NAME_MAX;
    name[n] = '\0';
    return rlp_dl_add(url, name, &from);
}

esp_err_t rlp_find_save_project(const char *repo) {
    char url[140], name[RLP_DLL_FILE_MAX + 1U];
    const char *slash = strchr(repo, '/');
    if (!slash) return ESP_ERR_INVALID_ARG;
    snprintf(url, sizeof(url), "https://codeload.github.com/%s/zip/HEAD", repo);
    snprintf(name, sizeof(name), "%.70s.zip", slash + 1);
    return rlp_dl_add_other(url, name);
}
