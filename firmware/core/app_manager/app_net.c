#include "app_manager/app_net.h"
#include "board.h"

#if RLP_HAS_APP_FIX

#include <stdlib.h>
#include <string.h>

#include "app_manager/monitor_image.h"
#include "esp_app_format.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/sha256.h"
#include "vault/vault.h"

#define SECTOR   4096U
#define MON_BOX  20U        /* In the monitor: address of mon_net (monitor/vectors.S) */
#define FAR_BACK 0x4000U    /* A module of another version can have another size */

/* Changes a few bytes in flash. buf: one sector */
static esp_err_t change(const esp_partition_t *p, uint32_t at, const uint8_t *d, uint32_t n, uint8_t *buf) {
    while (n > 0U) {
        const uint32_t base = at & ~(SECTOR - 1U), k = base + SECTOR - at < n ? base + SECTOR - at : n;
        esp_err_t err = esp_partition_read(p, base, buf, SECTOR);
        if (err != ESP_OK) return err;
        memcpy(buf + (at - base), d, k);
        err = esp_partition_erase_range(p, base, SECTOR);
        if (err == ESP_OK) err = esp_partition_write(p, base, buf, SECTOR);
        if (err != ESP_OK) return err;
        at += k;
        d += k;
        n -= k;
    }
    return ESP_OK;
}

static void new_key(char key[NET_KEY_LEN]) {
    static const char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    uint8_t r[NET_KEY_LEN];
    rlp_vault_fill_random(r, sizeof(r));
    for (uint32_t i = 0; i < NET_KEY_LEN; ++i) key[i] = kLetters[r[i] & 63U];
}

static uint32_t rd32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

esp_err_t rlp_net_add(const esp_partition_t *part, uint32_t app_len, uint32_t room_at, uint32_t room_addr) {
    const uint32_t size = rlp_net_size();
    if (!part || app_len > part->size || room_at < 24U || room_at + size > app_len) return ESP_ERR_NOT_SUPPORTED;
    const void *map = NULL;
    esp_partition_mmap_handle_t mh;
    if (esp_partition_mmap(part, 0, app_len, ESP_PARTITION_MMAP_DATA, &map, &mh) != ESP_OK) {
        rlp_log_event(RLP_LOG_WARN, "net", "App not readable in one piece: no picture over Wi-Fi");
        return ESP_ERR_NOT_SUPPORTED;
    }
    const uint8_t *const img = map;
    const int64_t t0 = esp_timer_get_time();
    net_found_t f;
    const net_err_t found = rlp_net_find(img, app_len, &f);
    uint32_t end = 24U;
    for (uint8_t i = 0; i < img[1] && end + 8U <= app_len; ++i) end += 8U + rd32(img + end + 4U);
    const uint32_t sum_at = end | 15U;
    const bool has_hash = img[23] == 1U;
    const bool fits = found == NET_OK && sum_at + 1U + (has_hash ? 32U : 0U) == app_len;
    uint8_t old[4] = { 0 }, sum = 0;
    if (fits) {
        memcpy(old, img + f.pointer_at, sizeof(old));
        sum = img[sum_at];
    }
    esp_partition_munmap(mh);
    rlp_log_event(RLP_LOG_INFO, "net", "Search in the app: result %d (%u), %u ms", (int)found, (unsigned)f.missing,
                  (unsigned)((esp_timer_get_time() - t0) / 1000));
    if (!fits) return ESP_ERR_NOT_SUPPORTED;

    uint8_t *const buf = malloc(SECTOR);
    uint32_t *const mod = malloc(size);
    if (!buf || !mod) {
        free(buf);
        free(mod);
        return ESP_ERR_NOT_SUPPORTED;
    }
    char key[NET_KEY_LEN];
    new_key(key);
    rlp_net_build(mod, &f, room_addr, rd32(k_monitor_image + MON_BOX), key);
    /* The room holds an even number of 0xFF, which count nothing in the checksum */
    for (uint32_t i = 0; i < size; ++i) sum ^= ((const uint8_t *)mod)[i];
    const uint32_t entry = rlp_net_entry(room_addr);
    uint8_t now[4];
    memcpy(now, &entry, sizeof(now));
    for (int i = 0; i < 4; ++i) sum ^= (uint8_t)(old[i] ^ now[i]);

    esp_err_t err = esp_partition_write(part, room_at, mod, size);
    free(mod);
    if (err == ESP_OK) err = change(part, f.pointer_at, now, sizeof(now), buf);
    if (err == ESP_OK) err = change(part, sum_at, &sum, 1U, buf);
    if (err == ESP_OK && has_hash) {
        uint8_t h[32];
        mbedtls_sha256_context sha;
        mbedtls_sha256_init(&sha);
        mbedtls_sha256_starts(&sha, 0);
        for (uint32_t at = 0; at <= sum_at && err == ESP_OK;) {
            const uint32_t n = sum_at + 1U - at < SECTOR ? sum_at + 1U - at : SECTOR;
            err = esp_partition_read(part, at, buf, n);
            mbedtls_sha256_update(&sha, buf, n);
            at += n;
        }
        mbedtls_sha256_finish(&sha, h);
        mbedtls_sha256_free(&sha);
        if (err == ESP_OK) err = change(part, sum_at + 1U, h, sizeof(h), buf);
    }
    free(buf);
    /* Not NOT_SUPPORTED: from here on the image counts as damaged */
    return err == ESP_ERR_NOT_SUPPORTED ? ESP_FAIL : err;
}

bool rlp_net_installed_key(char key[NET_KEY_LEN + 1U]) {
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    esp_image_header_t img;
    if (!part || esp_partition_read(part, 0, &img, sizeof(img)) != ESP_OK || img.magic != ESP_IMAGE_HEADER_MAGIC ||
        img.segment_count > ESP_IMAGE_MAX_SEGMENTS) return false;
    uint32_t at = sizeof(img);
    for (uint8_t i = 0; i < img.segment_count && at < part->size; ++i) {
        esp_image_segment_header_t h;
        if (esp_partition_read(part, at, &h, sizeof(h)) != ESP_OK || h.data_len > part->size - at) return false;
        at += sizeof(h) + h.data_len;
        if (h.load_addr < 0x400D0000U || h.load_addr >= 0x40400000U || h.data_len < FAR_BACK) continue;
        uint8_t start[RLP_NET_START];
        for (uint32_t back = 128U; back <= FAR_BACK; back += 16U) {
            /* The module that this launcher makes first, then others */
            const uint32_t from = at - (back == 128U ? rlp_net_size() : back);
            uint32_t mark;
            if (esp_partition_read(part, from, &mark, sizeof(mark)) != ESP_OK) return false;
            if (mark != 0x52454553U) continue; /* "SEER" */
            if (esp_partition_read(part, from, start, sizeof(start)) == ESP_OK && rlp_net_key_of(start, key)) return true;
        }
        return false;
    }
    return false;
}

#else

esp_err_t rlp_net_add(const esp_partition_t *part, uint32_t app_len, uint32_t room_at, uint32_t room_addr) {
    (void)part; (void)app_len; (void)room_at; (void)room_addr;
    return ESP_ERR_NOT_SUPPORTED;
}
bool rlp_net_installed_key(char key[NET_KEY_LEN + 1U]) {
    (void)key;
    return false;
}

#endif
