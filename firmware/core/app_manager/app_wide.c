#include "app_manager/app_wide.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "app_manager/app_prefs.h"
#include "app_manager/app_space.h"
#include "app_manager/loader_image.h"
#include "app_manager/parts.h"
#include "configuration_manager/configuration_manager.h"
#include "board.h"
#include "display/ili9341_driver.h"
#include "esp_ota_ops.h"
#include "esp_rom_crc.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/sha256.h"
#include "storage_manager/fast_read.h"
#include "storage_manager/storage_manager.h"
#include "update_manager/update_manager.h"

#define DIR_PATH   "/sdcard/overseer"
#define CHUNK      4096U
#define LDR_REGION (LDR_PART_OFFSET - RLP_SPACE_OFFSET) /* Seen from the app space */

_Static_assert(sizeof(k_loader_image) <= LDR_DESC_OFFSET, "The loader runs into its description");

bool rlp_wide_possible(void) {
    return RLP_HAS_LOADER && RLP_BOARD_TUNED && rlp_space_can_write() && rlp_update_get_status()->crash_guard && rlp_storage_sd_available();
}

uint32_t rlp_wide_max_bytes(void) {
    if (rlp_wide_possible()) return RLP_WIDE_SPACE;
    const uint32_t n = rlp_update_get_status()->max_app_bytes;
    return n ? n : RLP_SPACE_SIZE;
}

/* Two sectors take turns, so a power loss never leaves the loader without a description. */
static bool desc_read(ldr_desc_t *out, uint32_t *next) {
    const esp_partition_t *reg = rlp_space_region();
    bool found = false;
    ldr_desc_t d;
    if (next) *next = 0U;
    for (uint32_t i = 0U; reg && i < 2U; ++i) {
        if (esp_partition_read(reg, LDR_REGION + LDR_DESC_OFFSET + i * LDR_SECTOR, &d, sizeof(d)) != ESP_OK ||
            d.magic != LDR_DESC_MAGIC || d.crc != esp_rom_crc32_le(0U, (const uint8_t *)&d, offsetof(ldr_desc_t, crc))) {
            continue;
        }
        if (!found || (int32_t)(d.seq - out->seq) > 0) {
            *out = d;
            if (next) *next = i ^ 1U;
        }
        found = true;
    }
    return found;
}

static esp_err_t desc_write(ldr_desc_t *d) {
    const esp_partition_t *reg = rlp_space_region();
    ldr_desc_t old;
    uint32_t to = 0U;
    memset(&old, 0, sizeof(old));
    if (!reg) return ESP_ERR_NOT_SUPPORTED;
    desc_read(&old, &to);
    d->magic = LDR_DESC_MAGIC;
    d->seq = old.seq + 1U;
    d->crc = esp_rom_crc32_le(0U, (const uint8_t *)d, offsetof(ldr_desc_t, crc));
    const uint32_t at = LDR_REGION + LDR_DESC_OFFSET + to * LDR_SECTOR;
    esp_err_t err = esp_partition_erase_range(reg, at, LDR_SECTOR);
    if (err == ESP_OK) err = esp_partition_write(reg, at, d, sizeof(*d));
    if (err == ESP_OK) err = esp_partition_read(reg, at, &old, sizeof(old));
    return err == ESP_OK && memcmp(&old, d, sizeof(*d)) != 0 ? ESP_ERR_INVALID_CRC : err;
}

bool rlp_wide_app(ldr_desc_t *out) {
    rlp_space_plan_t p;
    ldr_desc_t d;
    rlp_space_current(&p);
    if (!p.wide || !desc_read(&d, NULL)) return false;
    d.app_name[sizeof(d.app_name) - 1U] = '\0';
    d.app_version[sizeof(d.app_version) - 1U] = '\0';
    if (out) *out = d;
    return true;
}

FILE *rlp_wide_create(void) {
    uint64_t total = 0, avail = 0;
    if (!rlp_wide_possible()) return NULL;
    mkdir(DIR_PATH, 0755);
    unlink(RLP_WIDE_APP_PATH);
    if (esp_vfs_fat_info("/sdcard", &total, &avail) != ESP_OK || avail < 2U * LDR_HEAD_MAX + 0x100000U) return NULL;
    return fopen(RLP_WIDE_APP_PATH, "wb");
}

/* Is the loader of this version in flash already? */
static bool loader_there(uint8_t *buf) {
    const esp_partition_t *reg = rlp_space_region();
    mbedtls_sha256_context sha;
    uint8_t is[32];
    bool ok = reg != NULL;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    for (uint32_t at = 0U; ok && at < sizeof(k_loader_image); at += CHUNK) {
        const uint32_t n = sizeof(k_loader_image) - at < CHUNK ? sizeof(k_loader_image) - at : CHUNK;
        ok = esp_partition_read(reg, LDR_REGION + at, buf, n) == ESP_OK;
        mbedtls_sha256_update(&sha, buf, n);
    }
    mbedtls_sha256_finish(&sha, is);
    mbedtls_sha256_free(&sha);
    return ok && rlp_part_is(RLP_PART_LOADER, is);
}

static esp_err_t loader_write(uint8_t *buf) {
    if (loader_there(buf)) return ESP_OK;
    uint8_t *const img = rlp_part_load(RLP_PART_LOADER); /* Before the erase */
    if (!img) return ESP_ERR_NOT_FOUND;
    const esp_partition_t *reg = rlp_space_region();
    esp_err_t err = esp_partition_erase_range(reg, LDR_REGION, LDR_DESC_OFFSET);
    if (err == ESP_OK) err = esp_partition_write(reg, LDR_REGION, img, sizeof(k_loader_image));
    free(img);
    return err == ESP_OK && !loader_there(buf) ? ESP_ERR_INVALID_CRC : err;
}

bool rlp_wide_has_loader(void) {
    uint8_t *buf = malloc(CHUNK);
    bool ok = buf && loader_there(buf);
    free(buf);
    if (ok) return true;
    void *img = rlp_part_load(RLP_PART_LOADER);
    free(img);
    return img != NULL;
}

static esp_err_t file_sha(const char *path, uint32_t len, uint8_t *buf, uint8_t out[32]) {
    struct stat st;
    if (stat(path, &st) != 0 || (uint32_t)st.st_size != len) return ESP_ERR_NOT_FOUND;
    FILE *f = rlp_open_fast(path);
    if (!f) return ESP_ERR_NOT_FOUND;
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    size_t n;
    uint32_t got = 0U;
    while ((n = fread(buf, 1, CHUNK, f)) > 0U) {
        mbedtls_sha256_update(&sha, buf, n);
        got += (uint32_t)n;
    }
    fclose(f);
    mbedtls_sha256_finish(&sha, out);
    mbedtls_sha256_free(&sha);
    return got == len ? ESP_OK : ESP_FAIL;
}

/* Copies the running launcher to the card, unless the same copy is there. */
static esp_err_t home_write(ldr_desc_t *d, uint8_t *buf) {
    uint8_t sha[32], got[32];
    uint32_t len = 0U;
    esp_err_t err = rlp_update_get_running_sha256(sha, &len);
    if (err != ESP_OK) return err;
    const bool current = d->home_len == len && memcmp(d->home_sha, sha, sizeof(sha)) == 0;
    d->home_len = len;
    memcpy(d->home_sha, sha, sizeof(sha));
    struct stat st;
    /* The loader checks the content before it touches anything. */
    if (current && stat(RLP_WIDE_HOME_PATH, &st) == 0 && (uint32_t)st.st_size == len) return ESP_OK;
    if (len > LDR_HEAD_MAX) return ESP_ERR_INVALID_SIZE;

    const esp_partition_t *run = esp_ota_get_running_partition();
    FILE *f = fopen(RLP_WIDE_HOME_PATH, "wb");
    if (!f) return ESP_FAIL;
    for (uint32_t at = 0U; err == ESP_OK && at < len; at += CHUNK) {
        const uint32_t n = len - at < CHUNK ? len - at : CHUNK;
        err = esp_partition_read(run, at, buf, n);
        if (err == ESP_OK && fwrite(buf, 1, n, f) != n) err = ESP_FAIL;
        vTaskDelay(1);
    }
    if (fclose(f) != 0) err = ESP_FAIL;
    if (err == ESP_OK) err = file_sha(RLP_WIDE_HOME_PATH, len, buf, got);
    if (err == ESP_OK && memcmp(got, sha, sizeof(sha)) != 0) err = ESP_ERR_INVALID_CRC;
    if (err != ESP_OK) unlink(RLP_WIDE_HOME_PATH);
    return err;
}

static uint16_t rgb565(uint32_t c) {
    return (uint16_t)(((c >> 8) & 0xF800U) | ((c >> 5) & 0x07E0U) | ((c >> 3) & 0x001FU));
}

/* The loader's screen looks like the launcher's. */
static void set_look(ldr_desc_t *d) {
    const rlp_config_t *cfg = rlp_cfg_get();
    d->madctl = g_board.madctl[(cfg->rotation - (rlp_lcd_is_upright() ? 1U : 0U)) & 3U];
    if (rlp_pref_get(RLP_PREF_LCD_COLORS) & 2U) d->madctl ^= 0x08U;
    d->bg = rgb565(cfg->theme_bg);
    d->text = rgb565(cfg->theme_text);
    d->accent = rgb565(cfg->theme_accent);
}

esp_err_t rlp_wide_finish(const ldr_desc_t *app) {
    uint8_t *buf = malloc(CHUNK);
    if (!buf) return ESP_ERR_NO_MEM;
    ldr_desc_t d = *app;
    set_look(&d);
    esp_err_t err = home_write(&d, buf);
    if (err == ESP_OK) err = loader_write(buf);
    if (err == ESP_OK) err = desc_write(&d);
    free(buf);
    if (err != ESP_OK) rlp_log_event(RLP_LOG_ERR, "wide", "Large app not finished: %s", esp_err_to_name(err));
    return err;
}

esp_err_t rlp_wide_prepare_start(void) {
    ldr_desc_t d;
    if (!rlp_wide_app(&d)) return ESP_ERR_NOT_FOUND;
    struct stat st;
    if (!rlp_wide_possible() || stat(RLP_WIDE_APP_PATH, &st) != 0 || (uint32_t)st.st_size != d.head_len) {
        return ESP_ERR_NOT_FINISHED;
    }
    uint8_t *buf = malloc(CHUNK);
    if (!buf) return ESP_ERR_NO_MEM;
    const ldr_desc_t old = d;
    set_look(&d);
    esp_err_t err = home_write(&d, buf);
    if (err == ESP_OK) err = loader_write(buf);
    if (err == ESP_OK && memcmp(&old, &d, sizeof(d)) != 0) err = desc_write(&d);
    free(buf);
    return err;
}

void rlp_wide_forget(void) {
    const esp_partition_t *reg = rlp_space_region();
    if (reg) esp_partition_erase_range(reg, LDR_REGION + LDR_DESC_OFFSET, 2U * LDR_SECTOR);
    if (rlp_storage_sd_available()) {
        unlink(RLP_WIDE_APP_PATH);
        unlink(RLP_WIDE_HOME_PATH);
    }
}
