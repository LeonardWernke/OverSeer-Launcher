#include "app_manager/app_rules.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

#define RULE_NS  "seer_pref"
#define RULE_KEY "app_rules"

static uint32_t          s_list[RLP_RULE_MAX];
static bool              s_read;
static StaticSemaphore_t s_mem;
static SemaphoreHandle_t s_lock;
static portMUX_TYPE      s_mux = portMUX_INITIALIZER_UNLOCKED;

/* The screen, the web page and an install each run in a task of their own. */
static void lock(void) {
    taskENTER_CRITICAL(&s_mux);
    if (!s_lock) s_lock = xSemaphoreCreateMutexStatic(&s_mem);
    taskEXIT_CRITICAL(&s_mux);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_read) return;
    s_read = true;
    nvs_handle_t h;
    size_t len = sizeof(s_list);
    if (nvs_open(RULE_NS, NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, RULE_KEY, s_list, &len) != ESP_OK || len != sizeof(s_list)) memset(s_list, 0, sizeof(s_list));
    nvs_close(h);
}

uint8_t rlp_rule_get(const char *name) {
    lock();
    const uint8_t f = rlp_rule_find(s_list, rlp_rule_key(name));
    xSemaphoreGive(s_lock);
    return f;
}

esp_err_t rlp_rule_set(const char *name, uint8_t flags) {
    const uint32_t key = rlp_rule_key(name);
    if (key == 0U) return ESP_ERR_INVALID_ARG;
    lock();
    esp_err_t err = ESP_OK;
    if (rlp_rule_find(s_list, key) != (flags & RLP_RULE_FLAGS)) {
        nvs_handle_t h;
        err = rlp_rule_put(s_list, key, flags) ? nvs_open(RULE_NS, NVS_READWRITE, &h) : ESP_ERR_NO_MEM;
        if (err == ESP_OK) {
            err = nvs_set_blob(h, RULE_KEY, s_list, sizeof(s_list));
            if (err == ESP_OK) err = nvs_commit(h);
            nvs_close(h);
        }
        if (err != ESP_OK) { /* What is stored counts: read it again */
            memset(s_list, 0, sizeof(s_list));
            s_read = false;
        }
    }
    xSemaphoreGive(s_lock);
    return err;
}

void rlp_rule_rename(const char *from, const char *to) {
    const uint8_t f = rlp_rule_get(from);
    if (f == 0U || rlp_rule_key(from) == rlp_rule_key(to)) return;
    if (rlp_rule_set(to, f) == ESP_OK) rlp_rule_set(from, 0U);
}
