#include "app_manager/parts.h"
#include "board.h"

#if RLP_HAS_APP_FIX

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "app_manager/parts_table.h"
#include "configuration_manager/configuration_manager.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/sha256.h"
#include "network_manager/http_stream.h"
#include "network_manager/network_manager.h"
#include "rlp_version.h"
#include "storage_manager/storage_manager.h"

#define DIR_PATH  "/sdcard/overseer"
#define FILE_NAME "parts-" PARTS_ID ".bin"
#define FILE_PATH DIR_PATH "/" FILE_NAME
#define FIRST_TRY 60U    /* Seconds after the start */
#define NEXT_TRY  21600U /* Also the wait after a failure: a version that is not released has no file */

_Static_assert(sizeof(k_parts) / sizeof(k_parts[0]) == RLP_PART_COUNT, "Run scripts/build_parts.py");

static volatile bool s_getting;

bool rlp_part_is(rlp_part_t id, const uint8_t sha[32]) { return memcmp(sha, k_parts[id].sha, 32U) == 0; }

static void *load_from(const char *path, rlp_part_t id) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *p = malloc(k_parts[id].len), sha[32];
    bool ok = p && fseek(f, (long)k_parts[id].at, SEEK_SET) == 0 && fread(p, 1, k_parts[id].len, f) == k_parts[id].len;
    fclose(f);
    /* Checked in memory: what is used later is what was checked. */
    if (ok) ok = mbedtls_sha256(p, k_parts[id].len, sha, 0) == 0 && rlp_part_is(id, sha);
    if (ok) return p;
    free(p);
    return NULL;
}

void *rlp_part_load(rlp_part_t id) {
    void *p = rlp_storage_sd_available() ? load_from(FILE_PATH, id) : NULL;
    if (!p) rlp_log_event(RLP_LOG_WARN, "parts", "Part %d is not on the card", (int)id);
    return p;
}

static bool all_right(const char *path) {
    for (int i = 0; i < RLP_PART_COUNT; ++i) {
        void *p = load_from(path, (rlp_part_t)i);
        free(p);
        if (!p) return false;
    }
    return true;
}

typedef struct {
    FILE  *f;
    bool (*should_stop)(void *);
    void  *user;
} get_t;

static bool get_data(void *user, const uint8_t *d, size_t len) { return fwrite(d, 1, len, ((get_t *)user)->f) == len; }
static bool get_stop(void *user) {
    const get_t *g = user;
    return g->should_stop && g->should_stop(g->user);
}

static bool get(bool (*should_stop)(void *), void *user) {
    if (!rlp_net_is_connected() || !rlp_http_ensure_sntp(10000)) return false;
    const rlp_config_t *cfg = rlp_cfg_get();
    char url[200];
    const int n = snprintf(url, sizeof(url), "https://github.com/%s/%s/releases/download/v%s/" FILE_NAME, cfg->repo_owner,
                           cfg->repo_name, RLP_FW_VERSION);
    if (n <= 0 || n >= (int)sizeof(url)) return false;
    mkdir(DIR_PATH, 0755);
    get_t g = { .f = fopen(FILE_PATH ".part", "wb"), .should_stop = should_stop, .user = user };
    if (!g.f) return false;
    const rlp_http_stream_cfg_t hc = {
        .url = url, .timeout_ms = 10000, .buf_size = 2048, .max_retries = 1, .expected_size = PARTS_BYTES,
        .user = &g, .on_data = get_data, .should_cancel = get_stop, .background = !should_stop,
    };
    rlp_http_stream_res_t res;
    bool ok = rlp_http_stream_get(&hc, &res) == ESP_OK;
    if (fclose(g.f) != 0) ok = false;
    ok = ok && all_right(FILE_PATH ".part");
    if (ok) {
        unlink(FILE_PATH);
        ok = rename(FILE_PATH ".part", FILE_PATH) == 0;
    } else {
        unlink(FILE_PATH ".part");
    }
    rlp_log_event(ok ? RLP_LOG_INFO : RLP_LOG_WARN, "parts", ok ? "File for the card is there" : "No file for the card (%s)",
                  res.err[0] ? res.err : "damaged");
    return ok;
}

bool rlp_parts_ensure(bool (*should_stop)(void *), void *user) {
    if (!RLP_BOARD_TUNED || !rlp_storage_sd_available()) return false;
    for (int i = 0; s_getting && i < 200; ++i) vTaskDelay(pdMS_TO_TICKS(100)); /* The background one is at it */
    if (all_right(FILE_PATH)) return true;
    if (s_getting) return false;
    s_getting = true;
    const bool ok = get(should_stop, user);
    s_getting = false;
    return ok;
}

static void task(void *arg) {
    (void)arg;
    if (!all_right(FILE_PATH)) get(NULL, NULL);
    s_getting = false;
    vTaskDelete(NULL);
}

void rlp_parts_tick(void) {
    static uint32_t s_next = FIRST_TRY;
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000000);
    if (now < s_next || s_getting || !RLP_BOARD_TUNED || !rlp_storage_sd_available() || !rlp_net_is_connected()) return;
    struct stat st;
    s_next = now + NEXT_TRY;
    if (stat(FILE_PATH, &st) == 0 && st.st_size == PARTS_BYTES) return; /* The content is checked before each use */
    s_getting = true;
    if (xTaskCreate(task, "parts", 6144U, NULL, 3, NULL) != pdPASS) s_getting = false;
}

#else

void *rlp_part_load(rlp_part_t id) { (void)id; return NULL; }
bool rlp_part_is(rlp_part_t id, const uint8_t sha[32]) { (void)id; (void)sha; return false; }
bool rlp_parts_ensure(bool (*should_stop)(void *), void *user) { (void)should_stop; (void)user; return false; }
void rlp_parts_tick(void) {}

#endif
