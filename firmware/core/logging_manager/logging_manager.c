#include "logging_manager/logging_manager.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#define LOG_LOCAL_LEVEL ESP_LOG_INFO /* The project leaves out the messages of ESP-IDF */
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define RLP_BOOT_LOG_PATH      "/storage/boot.log"
#define RLP_BOOT_LOG_MAX_BYTES (16 * 1024)

static SemaphoreHandle_t s_lock = NULL;
static rlp_log_entry_t   s_ring[RLP_LOG_RING_CAP];
static size_t s_head = 0;
static size_t s_count = 0;
static bool   s_file_enabled = false;
static long   s_file_size = -1; /* Of the log file, -1: not known yet */

static const char *level_str(rlp_log_level_t lvl) {
    switch (lvl) {
        case RLP_LOG_WARN: return "WARN";
        case RLP_LOG_ERR:  return "ERR";
        default:           return "INFO";
    }
}

void rlp_log_init(void) {
    esp_log_level_set("*", ESP_LOG_INFO);
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    memset(s_ring, 0, sizeof(s_ring));
    s_head = 0;
    s_count = 0;
    s_file_enabled = false;
}

void rlp_log_enable_file(bool enabled) {
    s_file_enabled = enabled;
    s_file_size = -1; /* The file may be new or gone */
}

void rlp_log_event(rlp_log_level_t level, const char *tag, const char *fmt, ...) {
    char buf[RLP_LOG_MSG_MAX];
    char tag_buf[16];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    snprintf(tag_buf, sizeof(tag_buf), "%s", tag ? tag : "sys");

    const uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    if (level == RLP_LOG_ERR) {
        ESP_LOGE(tag_buf, "%s", buf);
    } else if (level == RLP_LOG_WARN) {
        ESP_LOGW(tag_buf, "%s", buf);
    } else {
        ESP_LOGI(tag_buf, "%s", buf);
    }

    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
    rlp_log_entry_t *slot = &s_ring[s_head];
    slot->uptime_ms = ms;
    slot->level = level;
    snprintf(slot->tag, sizeof(slot->tag), "%s", tag_buf);
    snprintf(slot->msg, sizeof(slot->msg), "%s", buf);

    s_head = (s_head + 1) % RLP_LOG_RING_CAP;
    if (s_count < RLP_LOG_RING_CAP) {
        s_count++;
    }

    if (s_file_enabled) {
        struct stat st;
        const char *mode = "a";
        /* Looking a file up is slow in SPIFFS, and this runs for every line. Only this function writes it. */
        if (s_file_size < 0) s_file_size = stat(RLP_BOOT_LOG_PATH, &st) == 0 ? (long)st.st_size : 0;
        if (s_file_size > RLP_BOOT_LOG_MAX_BYTES) {
            mode = "w";  /* Rotate on size cap to protect SPIFFS space */
            s_file_size = 0;
        }
        FILE *f = fopen(RLP_BOOT_LOG_PATH, mode);
        if (f) {
            const int n = fprintf(f, "[%lu] [%s] [%s] %s\n",
                                  (unsigned long)ms, level_str(level), tag_buf, buf);
            if (n > 0) s_file_size += n;
            fclose(f);
        }
    }
    if (s_lock) xSemaphoreGive(s_lock);
}

size_t rlp_log_count(void) {
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t c = s_count;
    if (s_lock) xSemaphoreGive(s_lock);
    return c;
}

bool rlp_log_get(size_t index_from_oldest, rlp_log_entry_t *out) {
    if (!out) return false;
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = false;
    if (index_from_oldest < s_count) {
        size_t start = (s_count == RLP_LOG_RING_CAP) ? s_head : 0;
        size_t idx = (start + index_from_oldest) % RLP_LOG_RING_CAP;
        *out = s_ring[idx];
        ok = true;
    }
    if (s_lock) xSemaphoreGive(s_lock);
    return ok;
}

void rlp_log_clear_ram(void) {
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
    s_head = 0;
    s_count = 0;
    if (s_lock) xSemaphoreGive(s_lock);
}
