#include "storage_manager/launcher_backup.h"
#include "app_manager/app_install.h"
#include "app_manager/app_space.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "storage_manager/fast_read.h"
#include "storage_manager/storage_manager.h"
#include "update_manager/update_manager.h"
#include "vault/vault_board.h"
#include "vault/vault_extra.h"

#define RLP_BKP_DIR         "/sdcard/launcher"
#define RLP_BKP_NVS_NS      "rlp_bkp"
#define RLP_BKP_NVS_KEY     "store"
#define RLP_BKP_CHUNK_SIZE  4096U
#define RLP_BKP_AUTO_STACK  6144U
#define RLP_BKP_REST_STACK  8192U

typedef struct {
    char                   name[RLP_BKP_NAME_MAX + 1U];
    char                   final_path[128];
    char                   part_path[140];
    uint8_t                sha_flash[RLP_BKP_SHA256_LEN];
    uint8_t                sha_file[RLP_BKP_SHA256_LEN];
    mbedtls_sha256_context sha;
    rlp_bkp_store_t        store;
    rlp_bkp_record_t       rec;
    rlp_bkp_store_t        before;
} bkp_auto_ctx_t;

typedef struct {
    char                   name[RLP_BKP_NAME_MAX + 1U];
    char                   path[128];
    rlp_bkp_store_t        store;
    rlp_bkp_record_t       rec;
    mbedtls_sha256_context sha;
    uint8_t                digest[RLP_BKP_SHA256_LEN];
    char                   hist[128];
} bkp_restore_ctx_t;

static SemaphoreHandle_t s_lock = NULL;
static volatile bool     s_cancel = false;
static volatile bool     s_again = false; /* Stopped for something else: start again later */
static rlp_bkp_status_t  s_status;
static char              s_running[RLP_BKP_NAME_MAX + 1U]; /* The copy of the launcher that runs now */

static bool store_load(rlp_bkp_store_t *out) {
    memset(out, 0, sizeof(*out));
    nvs_handle_t h = 0;
    if (nvs_open(RLP_BKP_NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    uint8_t enc[RLP_BKP_STORE_MAX_ENC];
    size_t sz = sizeof(enc);
    esp_err_t err = nvs_get_blob(h, RLP_BKP_NVS_KEY, enc, &sz);
    nvs_close(h);
    if (err != ESP_OK) return false;
    return rlp_bkp_store_decode(enc, sz, out);
}

static esp_err_t store_save(const rlp_bkp_store_t *store) {
    uint8_t enc[RLP_BKP_STORE_MAX_ENC];
    size_t len = rlp_bkp_store_encode(store, enc, sizeof(enc));
    if (len == 0U) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_BKP_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, RLP_BKP_NVS_KEY, enc, len);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static bool backup_file_matches_size(const char *name, uint32_t expected_size) {
    if (!rlp_bkp_name_matches(name) || expected_size == 0U) return false;
    char path[128];
    int n = snprintf(path, sizeof(path), "%s/%s", RLP_BKP_DIR, name);
    if (n <= 0 || (size_t)n >= sizeof(path)) return false;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return false;
    return (st.st_size > 0 && (uint64_t)st.st_size == (uint64_t)expected_size);
}

/* Only files this board recorded itself are ever deleted: another board may share the card. */
static void prune_old_backups(const rlp_bkp_store_t *before, const rlp_bkp_store_t *now) {
    for (uint8_t i = 0U; i < before->count && i < RLP_BKP_MAX_KEEP; ++i) {
        const char *name = before->entries[i].name;
        if (!rlp_bkp_name_matches(name) || rlp_bkp_store_find_name(now, name) >= 0) continue;
        char full[128];
        int n = snprintf(full, sizeof(full), "%s/%s", RLP_BKP_DIR, name);
        if (n > 0 && (size_t)n < sizeof(full) && unlink(full) == 0) {
            rlp_log_event(RLP_LOG_INFO, "bkp", "Removed old backup %s", name);
        }
    }
}

/* A backup that no longer matches is useless: forget it so the next start writes a new one. */
static void forget_record(const char *name) {
    rlp_bkp_store_t st;
    if (!store_load(&st)) return;
    int idx = rlp_bkp_store_find_name(&st, name);
    if (idx < 0) return;
    for (uint8_t i = (uint8_t)idx; i + 1U < st.count; ++i) st.entries[i] = st.entries[i + 1U];
    st.count--;
    store_save(&st);
}

static void set_restore_progress(uint8_t pct, const char *msg) {
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.pct = pct;
    if (msg) snprintf(s_status.msg, sizeof(s_status.msg), "%s", msg);
    xSemaphoreGive(s_lock);
}

static void finish_auto(bkp_auto_ctx_t *ctx, uint8_t *buf, FILE *f,
                        bool unlink_part, esp_err_t err, const char *msg) {
    if (f) fclose(f);
    free(buf);
    if (unlink_part && ctx && ctx->part_path[0]) {
        unlink(ctx->part_path);
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.backing_up = false;
        s_again = err == ESP_ERR_INVALID_STATE || err == ESP_ERR_NO_MEM;
        s_status.last_err = err;
        if (msg) snprintf(s_status.msg, sizeof(s_status.msg), "%s", msg);
        xSemaphoreGive(s_lock);
    }
    free(ctx);
    vTaskDelete(NULL);
}

static void set_running(const char *name) {
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_running, sizeof(s_running), "%s", name);
    if (s_lock) xSemaphoreGive(s_lock);
}

/* True: the file at final_path holds the running launcher. */
static bool file_is(bkp_auto_ctx_t *ctx, uint8_t *buf) {
    FILE *f = rlp_open_fast(ctx->final_path);
    if (!f) return false;
    mbedtls_sha256_init(&ctx->sha);
    mbedtls_sha256_starts(&ctx->sha, 0);
    size_t r;
    while (!s_cancel && (r = fread(buf, 1, RLP_BKP_CHUNK_SIZE, f)) > 0U) {
        mbedtls_sha256_update(&ctx->sha, buf, r);
        vTaskDelay(1);
    }
    const bool ok = !s_cancel && !ferror(f);
    mbedtls_sha256_finish(&ctx->sha, ctx->sha_file);
    mbedtls_sha256_free(&ctx->sha);
    fclose(f);
    return ok && memcmp(ctx->sha_flash, ctx->sha_file, RLP_BKP_SHA256_LEN) == 0;
}

static esp_err_t save_record(bkp_auto_ctx_t *ctx, uint32_t img_len) {
    memset(&ctx->rec, 0, sizeof(ctx->rec));
    snprintf(ctx->rec.name, sizeof(ctx->rec.name), "%s", ctx->name);
    ctx->rec.size_bytes = img_len;
    memcpy(ctx->rec.sha256, ctx->sha_flash, RLP_BKP_SHA256_LEN);
    ctx->before = ctx->store;
    rlp_bkp_store_upsert(&ctx->store, &ctx->rec);
    const esp_err_t err = store_save(&ctx->store);
    if (err == ESP_OK) {
        set_running(ctx->name);
        prune_old_backups(&ctx->before, &ctx->store);
    } else rlp_log_event(RLP_LOG_ERR, "bkp", "Failed saving backup record: %s", esp_err_to_name(err));
    return err;
}

static void auto_backup_task(void *arg) {
    (void)arg;
    bkp_auto_ctx_t *ctx = (bkp_auto_ctx_t *)calloc(1, sizeof(*ctx));
    if (!ctx) {
        finish_auto(NULL, NULL, NULL, false, ESP_ERR_NO_MEM, "No mem");
        return;
    }

    const rlp_ota_status_t *ota = rlp_update_get_status();
    const rlp_fw_meta_t *fw = rlp_update_get_meta();
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!rlp_storage_sd_available() || !running ||
        strcmp(ota->active_slot, "ota_0") != 0 ||
        !ota->running_img_valid || ota->pending_verify ||
        ota->active_used_bytes == 0U) {
        finish_auto(ctx, NULL, NULL, false, ESP_OK, NULL);
        return;
    }

    if (!rlp_bkp_build_filename(fw->version, fw->build_number, ctx->name, sizeof(ctx->name))) {
        rlp_log_event(RLP_LOG_WARN, "bkp", "Invalid backup filename for v%s", fw->version);
        finish_auto(ctx, NULL, NULL, false, ESP_ERR_INVALID_ARG, NULL);
        return;
    }

    if (s_cancel) {
        finish_auto(ctx, NULL, NULL, false, ESP_ERR_INVALID_STATE, "Cancelled");
        return;
    }

    /* No claim is held: this task only reads the running slot. Other operations cancel it. */
    if (rlp_update_get_active_op() != RLP_FLASH_OP_NONE) {
        finish_auto(ctx, NULL, NULL, false, ESP_ERR_INVALID_STATE, NULL);
        return;
    }

    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        snprintf(s_status.name, sizeof(s_status.name), "%s", ctx->name);
        snprintf(s_status.msg, sizeof(s_status.msg), "Checking SD backup...");
        xSemaphoreGive(s_lock);
    }

    uint32_t img_len = ota->active_used_bytes;
    uint8_t *buf = (uint8_t *)malloc(RLP_BKP_CHUNK_SIZE);
    if (!buf) {
        finish_auto(ctx, NULL, NULL, false, ESP_ERR_NO_MEM, "No mem");
        return;
    }

    /* Hash running image from flash first to skip duplicate backups. */
    mbedtls_sha256_init(&ctx->sha);
    mbedtls_sha256_starts(&ctx->sha, 0);
    for (uint32_t off = 0U; off < img_len; off += RLP_BKP_CHUNK_SIZE) {
        if (s_cancel) {
            mbedtls_sha256_free(&ctx->sha);
            finish_auto(ctx, buf, NULL, false, ESP_ERR_INVALID_STATE, "Cancelled");
            return;
        }
        uint32_t n = img_len - off;
        if (n > RLP_BKP_CHUNK_SIZE) n = RLP_BKP_CHUNK_SIZE;
        if (esp_partition_read(running, off, buf, n) != ESP_OK) {
            mbedtls_sha256_free(&ctx->sha);
            finish_auto(ctx, buf, NULL, false, ESP_FAIL, "Flash read err");
            return;
        }
        mbedtls_sha256_update(&ctx->sha, buf, n);
        taskYIELD();
    }
    mbedtls_sha256_finish(&ctx->sha, ctx->sha_flash);
    mbedtls_sha256_free(&ctx->sha);

    store_load(&ctx->store);
    int existing = rlp_bkp_store_find_sha(&ctx->store, ctx->sha_flash);
    if (existing >= 0 &&
        backup_file_matches_size(ctx->store.entries[existing].name,
                                 ctx->store.entries[existing].size_bytes)) {
        set_running(ctx->store.entries[existing].name);
        finish_auto(ctx, buf, NULL, false, ESP_OK, NULL);
        return;
    }

    struct stat dst_st;
    if (stat(RLP_BKP_DIR, &dst_st) != 0) {
        if (mkdir(RLP_BKP_DIR, 0755) != 0) {
            finish_auto(ctx, buf, NULL, false, ESP_FAIL, "SD mkdir failed");
            return;
        }
    }

    /* Builds under test share one version number, so a file with this name can hold another launcher. */
    bool have = false;
    unsigned nth = 1U;
    for (; nth <= RLP_BKP_SAME_MAX; ++nth) {
        if (!rlp_bkp_build_filename_nth(fw->version, fw->build_number, nth, ctx->name, sizeof(ctx->name))) {
            finish_auto(ctx, buf, NULL, false, ESP_ERR_INVALID_ARG, NULL);
            return;
        }
        snprintf(ctx->final_path, sizeof(ctx->final_path), "%s/%s", RLP_BKP_DIR, ctx->name);
        if (stat(ctx->final_path, &dst_st) != 0) break;
        have = (uint32_t)dst_st.st_size == img_len && file_is(ctx, buf);
        if (have) break;
        if (s_cancel) {
            finish_auto(ctx, buf, NULL, false, ESP_ERR_INVALID_STATE, "Cancelled");
            return;
        }
    }
    if (have) { /* Only the record is missing */
        const esp_err_t se = save_record(ctx, img_len);
        finish_auto(ctx, buf, NULL, false, se, se == ESP_OK ? "Saved" : "NVS save failed");
        return;
    }
    if (nth > RLP_BKP_SAME_MAX) {
        rlp_log_event(RLP_LOG_WARN, "bkp", "%u copies of v%s already: no new one", (unsigned)RLP_BKP_SAME_MAX, fw->version);
        finish_auto(ctx, buf, NULL, false, ESP_ERR_INVALID_STATE, "Too many copies");
        return;
    }
    snprintf(ctx->part_path, sizeof(ctx->part_path), "%s.part", ctx->final_path);

    FILE *f = fopen(ctx->part_path, "wb");
    if (!f) {
        finish_auto(ctx, buf, NULL, false, ESP_FAIL, "SD open failed");
        return;
    }

    rlp_log_event(RLP_LOG_INFO, "bkp", "Backing up %s (%lu B) to SD",
                  ctx->name, (unsigned long)img_len);

    for (uint32_t off = 0U; off < img_len; off += RLP_BKP_CHUNK_SIZE) {
        if (s_cancel) {
            finish_auto(ctx, buf, f, true, ESP_ERR_INVALID_STATE, "Cancelled");
            return;
        }
        uint32_t n = img_len - off;
        if (n > RLP_BKP_CHUNK_SIZE) n = RLP_BKP_CHUNK_SIZE;
        if (esp_partition_read(running, off, buf, n) != ESP_OK ||
            fwrite(buf, 1, n, f) != n) {
            finish_auto(ctx, buf, f, true, ESP_FAIL, "SD write failed");
            return;
        }
        vTaskDelay(1);
    }

    const bool flushed = fflush(f) == 0;
    if (fclose(f) != 0 || !flushed) {
        finish_auto(ctx, buf, NULL, true, ESP_FAIL, "SD flush failed");
        return;
    }

    /* Read the written .part file back and compare SHA-256 against flash before renaming. */
    f = rlp_open_fast(ctx->part_path);
    if (!f) {
        finish_auto(ctx, buf, NULL, true, ESP_FAIL, "SD verify open err");
        return;
    }

    mbedtls_sha256_init(&ctx->sha);
    mbedtls_sha256_starts(&ctx->sha, 0);
    uint32_t total = 0U;
    size_t r = 0U;
    while ((r = fread(buf, 1, RLP_BKP_CHUNK_SIZE, f)) > 0U) {
        if (s_cancel) {
            mbedtls_sha256_free(&ctx->sha);
            finish_auto(ctx, buf, f, true, ESP_ERR_INVALID_STATE, "Cancelled");
            return;
        }
        mbedtls_sha256_update(&ctx->sha, buf, r);
        total += (uint32_t)r;
        vTaskDelay(1);
    }
    bool io_err = (ferror(f) != 0);
    mbedtls_sha256_finish(&ctx->sha, ctx->sha_file);
    mbedtls_sha256_free(&ctx->sha);
    fclose(f);
    f = NULL;

    if (io_err || total != img_len ||
        memcmp(ctx->sha_flash, ctx->sha_file, RLP_BKP_SHA256_LEN) != 0) {
        rlp_log_event(RLP_LOG_WARN, "bkp", "SD backup read-back mismatch; removed .part");
        finish_auto(ctx, buf, NULL, true, ESP_ERR_INVALID_CRC, "SD verify mismatch");
        return;
    }

    if (rename(ctx->part_path, ctx->final_path) != 0) {
        finish_auto(ctx, buf, NULL, true, ESP_FAIL, "SD rename failed");
        return;
    }

    const esp_err_t serr = save_record(ctx, img_len);
    if (serr != ESP_OK) {
        finish_auto(ctx, buf, NULL, false, serr, "NVS save failed");
        return;
    }
    rlp_log_event(RLP_LOG_INFO, "bkp", "Saved launcher backup %s (%lu B)",
                  ctx->name, (unsigned long)img_len);
    finish_auto(ctx, buf, NULL, false, ESP_OK, "Saved");
}

static void finish_restore(bkp_restore_ctx_t *ctx, uint8_t *buf, FILE *f,
                           bool staging_active, bool erase_slot,
                           esp_err_t err, uint8_t pct, const char *msg) {
    if (f) fclose(f);
    free(buf);
    if (err != ESP_OK) rlp_vault_allow_old(false); /* "Go on" was for this one try */
    if (staging_active) {
        rlp_update_stage_abort();
    }
    if (erase_slot) {
        rlp_update_invalidate_alt_slot();
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.restoring = false;
        s_status.pct = pct;
        s_status.last_err = err;
        snprintf(s_status.msg, sizeof(s_status.msg), "%s", msg ? msg : "Failed");
        rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
        xSemaphoreGive(s_lock);
    } else {
        rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
    }
    rlp_log_event(err == ESP_OK ? RLP_LOG_INFO : RLP_LOG_WARN, "bkp",
                  "Restore %s: %s", ctx ? ctx->name : "?", msg ? msg : "Failed");
    free(ctx);
    vTaskDelete(NULL);
}

static void restore_task(void *arg) {
    bkp_restore_ctx_t *ctx = (bkp_restore_ctx_t *)arg;
    const rlp_ota_status_t *ota = rlp_update_get_status();

    if (ota->home_layout && ota->running_in_ota1) {
        finish_restore(ctx, NULL, NULL, false, false, ESP_ERR_INVALID_STATE, 0,
                       "Update not finished");
        return;
    }
    if (ota->pending_verify) {
        finish_restore(ctx, NULL, NULL, false, false, ESP_ERR_INVALID_STATE, 0,
                       "Launcher is PENDING_VERIFY");
        return;
    }
    if (ota->max_launcher_bytes > 0U && ctx->rec.size_bytes > ota->max_launcher_bytes) {
        finish_restore(ctx, NULL, NULL, false, false, ESP_ERR_INVALID_SIZE, 0,
                       "Backup too big");
        return;
    }

    snprintf(ctx->path, sizeof(ctx->path), "%s/%s", RLP_BKP_DIR, ctx->rec.name);
    if (!backup_file_matches_size(ctx->rec.name, ctx->rec.size_bytes)) {
        finish_restore(ctx, NULL, NULL, false, false, ESP_ERR_NOT_FOUND, 0,
                       "Backup changed on the card");
        return;
    }

    FILE *f = rlp_open_fast(ctx->path);
    if (!f) {
        finish_restore(ctx, NULL, NULL, false, false, ESP_FAIL, 0,
                       "Cannot open backup");
        return;
    }

    uint8_t *buf = (uint8_t *)malloc(RLP_BKP_CHUNK_SIZE);
    if (!buf) {
        finish_restore(ctx, NULL, f, false, false, ESP_ERR_NO_MEM, 0,
                       "Out of memory");
        return;
    }

    if (!rlp_vault_old_allowed()) {
        /* Before anything is changed. The SHA-256 below makes sure that the same file is written. */
        set_restore_progress(0, "Checking the copy...");
        size_t at = 0, got;
        bool knows = false;
        while (!knows && (got = fread(buf, 1, RLP_BKP_CHUNK_SIZE, f)) > 0U) knows = rlp_vault_mark_feed(&at, buf, got);
        if (!knows || fseek(f, 0, SEEK_SET) != 0) {
            finish_restore(ctx, buf, f, false, false, knows ? ESP_FAIL : ESP_ERR_INVALID_VERSION, 0,
                           knows ? "Cannot read backup" : "Turn the vault off first");
            return;
        }
    }
    /* The copy is staged in the app space, so the installed app and its data go away. */
    const esp_err_t oe = rlp_inst_save_old_data();
    if (oe != ESP_OK && oe != ESP_ERR_NOT_FOUND) {
        finish_restore(ctx, buf, f, false, false, oe, 0,
                       oe == ESP_ERR_INVALID_STATE ? "Open the vault first" : "App data not saved");
        return;
    }
    if (rlp_inst_keep_app() != ESP_OK) {
        finish_restore(ctx, buf, f, false, false, ESP_FAIL, 0,
                       "Installed app not saved");
        return;
    }
    /* With the space plan of the app, the slot in the partition table can be smaller than the launcher:
     * the bootloader would not start it. */
    if (rlp_space_reset() != ESP_OK) {
        finish_restore(ctx, buf, f, false, false, ESP_FAIL, 0,
                       "Space reset failed");
        return;
    }
    if (rlp_update_stage_begin(ctx->rec.size_bytes) != ESP_OK) {
        finish_restore(ctx, buf, f, false, false, ESP_FAIL, 0,
                       "Stage begin failed");
        return;
    }

    set_restore_progress(0, "Restoring launcher...");
    uint32_t written = 0U;
    uint8_t last_pct = 0U;
    while (written < ctx->rec.size_bytes) {
        if (s_cancel) {
            finish_restore(ctx, buf, f, true, true, ESP_ERR_INVALID_STATE, last_pct, "Cancelled");
            return;
        }
        size_t want = ctx->rec.size_bytes - written;
        if (want > RLP_BKP_CHUNK_SIZE) want = RLP_BKP_CHUNK_SIZE;
        size_t got = fread(buf, 1, want, f);
        if (got == 0U) {
            break;
        }
        if (rlp_update_stage_write(buf, (uint32_t)got) != ESP_OK) {
            finish_restore(ctx, buf, f, true, true, ESP_FAIL, last_pct, "Flash write failed");
            return;
        }
        written += (uint32_t)got;
        uint8_t pct = (uint8_t)(((uint64_t)written * 80ULL) / ctx->rec.size_bytes);
        if (pct != last_pct) {
            last_pct = pct;
            set_restore_progress(pct, "Restoring launcher...");
        }
    }
    fclose(f);
    f = NULL;

    if (written != ctx->rec.size_bytes) {
        finish_restore(ctx, buf, NULL, true, true, ESP_ERR_INVALID_SIZE, last_pct,
                       "Backup changed on the card");
        return;
    }

    /* Compare SHA-256 of bytes read back from flash against the board's NVS record. */
    set_restore_progress(80, "Verifying flash...");
    mbedtls_sha256_init(&ctx->sha);
    mbedtls_sha256_starts(&ctx->sha, 0);
    uint32_t off = 0U;
    while (off < written) {
        uint32_t n = written - off;
        if (n > RLP_BKP_CHUNK_SIZE) n = RLP_BKP_CHUNK_SIZE;
        if (rlp_update_stage_read(off, buf, n) != ESP_OK) {
            mbedtls_sha256_free(&ctx->sha);
            finish_restore(ctx, buf, NULL, true, true, ESP_FAIL, last_pct,
                           "Flash readback failed");
            return;
        }
        mbedtls_sha256_update(&ctx->sha, buf, n);
        off += n;
        uint8_t pct = (uint8_t)(80U + (((uint64_t)off * 18ULL) / written));
        if (pct != last_pct) {
            last_pct = pct;
            set_restore_progress(pct, "Verifying flash...");
        }
    }
    mbedtls_sha256_finish(&ctx->sha, ctx->digest);
    mbedtls_sha256_free(&ctx->sha);
    free(buf);
    buf = NULL;

    if (memcmp(ctx->digest, ctx->rec.sha256, RLP_BKP_SHA256_LEN) != 0) {
        snprintf(ctx->hist, sizeof(ctx->hist), "ABORT BKP %.32s SHA_MISMATCH", ctx->rec.name);
        rlp_update_record_history(ctx->hist);
        forget_record(ctx->rec.name);
        finish_restore(ctx, NULL, NULL, true, true, ESP_ERR_INVALID_CRC, last_pct,
                       "Backup changed on the card");
        return;
    }

    esp_err_t cerr = rlp_update_stage_commit(NULL);
    if (cerr != ESP_OK) {
        finish_restore(ctx, NULL, NULL, false, true, cerr, last_pct, "Verify err");
        return;
    }

    snprintf(ctx->hist, sizeof(ctx->hist), "OK BKP %.32s %luB",
             ctx->rec.name, (unsigned long)written);
    rlp_update_record_history(ctx->hist);
    set_restore_progress(100, "Restarting...");
    rlp_log_event(RLP_LOG_INFO, "bkp", "Restored %s; rebooting into PENDING_VERIFY", ctx->rec.name);
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
    finish_restore(ctx, NULL, NULL, false, false, ESP_OK, 100, "Restarting...");
}

void rlp_launcher_bkp_init(void) {
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    memset(&s_status, 0, sizeof(s_status));
    s_cancel = false;
}

void rlp_launcher_bkp_start_auto(void) {
    if (!s_lock) rlp_launcher_bkp_init();
    const rlp_ota_status_t *ota = rlp_update_get_status();
    if (!rlp_storage_sd_available() ||
        strcmp(ota->active_slot, "ota_0") != 0 ||
        !ota->running_img_valid || ota->pending_verify) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_status.backing_up || s_status.restoring) {
        xSemaphoreGive(s_lock);
        return;
    }
    s_cancel = false;
    s_status.backing_up = true;
    xSemaphoreGive(s_lock);

    if (xTaskCreate(auto_backup_task, "bkp_auto", RLP_BKP_AUTO_STACK, NULL, 1, NULL) != pdPASS) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.backing_up = false;
        xSemaphoreGive(s_lock);
    }
}

void rlp_launcher_bkp_resume(void) {
    if (s_again && rlp_update_get_active_op() == RLP_FLASH_OP_NONE) {
        s_again = false;
        rlp_launcher_bkp_start_auto();
    }
}

void rlp_launcher_bkp_cancel(void) {
    s_cancel = true;
}

bool rlp_launcher_bkp_yield(void) {
    if (rlp_launcher_bkp_is_restoring()) return false;
    rlp_launcher_bkp_cancel();
    return rlp_launcher_bkp_wait_idle(3000U);
}

bool rlp_launcher_bkp_wait_idle(uint32_t timeout_ms) {
    uint32_t waited = 0U;
    while (waited < timeout_ms) {
        if (!rlp_launcher_bkp_is_busy()) return true;
        vTaskDelay(pdMS_TO_TICKS(20));
        waited += 20U;
    }
    return !rlp_launcher_bkp_is_busy();
}

size_t rlp_launcher_bkp_list(rlp_bkp_entry_t *out, size_t max_out) {
    if (!rlp_storage_sd_available()) return 0U;
    rlp_bkp_store_t store;
    if (!store_load(&store)) return 0U;

    size_t found = 0U;
    for (uint8_t i = 0U; i < store.count && i < RLP_BKP_MAX_KEEP; ++i) {
        const rlp_bkp_record_t *rec = &store.entries[i];
        if (!backup_file_matches_size(rec->name, rec->size_bytes)) continue;
        if (out && found < max_out) {
            rlp_bkp_entry_t *e = &out[found];
            memset(e, 0, sizeof(*e));
            snprintf(e->name, sizeof(e->name), "%s", rec->name);
            rlp_bkp_parse_filename(rec->name, e->version, sizeof(e->version), &e->build_num);
            e->size_bytes = rec->size_bytes;
            memcpy(e->sha256, rec->sha256, RLP_BKP_SHA256_LEN);
        }
        found++;
    }
    return (out && found > max_out) ? max_out : found;
}

bool rlp_launcher_bkp_has_any(void) {
    return rlp_launcher_bkp_list(NULL, 0U) > 0U;
}

/* Prefer another launcher than the running one: restoring the same changes nothing. */
bool rlp_launcher_bkp_get_latest(rlp_bkp_entry_t *out) {
    rlp_bkp_entry_t e[RLP_BKP_MAX_KEEP];
    size_t n = rlp_launcher_bkp_list(e, RLP_BKP_MAX_KEEP);
    if (n == 0U) return false;
    const rlp_fw_meta_t *fw = rlp_update_get_meta();
    char cur[RLP_BKP_NAME_MAX + 1U];
    size_t pick = 0U;
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(cur, sizeof(cur), "%s", s_running);
    if (s_lock) xSemaphoreGive(s_lock);
    if (n > 1U && (cur[0] || rlp_bkp_build_filename(fw->version, fw->build_number, cur, sizeof(cur))) &&
        strcmp(e[0].name, cur) == 0) {
        pick = 1U;
    }
    if (out) *out = e[pick];
    return true;
}

esp_err_t rlp_launcher_bkp_start_restore(const char *filename) {
    if (!s_lock) rlp_launcher_bkp_init();
    if (!rlp_bkp_name_matches(filename)) return ESP_ERR_INVALID_ARG;
    if (!rlp_storage_sd_available()) return ESP_ERR_NOT_FOUND;

    rlp_launcher_bkp_cancel();
    rlp_launcher_bkp_wait_idle(1000U);

    const rlp_ota_status_t *ota = rlp_update_get_status();
    if (ota->home_layout && ota->running_in_ota1) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.last_err = ESP_ERR_INVALID_STATE;
        snprintf(s_status.msg, sizeof(s_status.msg), "Update not finished");
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }

    bkp_restore_ctx_t *ctx = (bkp_restore_ctx_t *)calloc(1, sizeof(*ctx));
    if (!ctx) return ESP_ERR_NO_MEM;
    if (!store_load(&ctx->store)) {
        free(ctx);
        return ESP_ERR_NOT_FOUND;
    }
    int idx = rlp_bkp_store_find_name(&ctx->store, filename);
    if (idx < 0) {
        free(ctx);
        return ESP_ERR_NOT_FOUND;
    }
    ctx->rec = ctx->store.entries[idx];
    snprintf(ctx->name, sizeof(ctx->name), "%s", ctx->rec.name);
    if (!backup_file_matches_size(ctx->rec.name, ctx->rec.size_bytes)) {
        free(ctx);
        return ESP_ERR_NOT_FOUND;
    }
    if (!rlp_update_claim_op(RLP_FLASH_OP_SD_INSTALL)) {
        free(ctx);
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cancel = false;
    s_status.restoring = true;
    s_status.pct = 0U;
    s_status.last_err = ESP_OK;
    snprintf(s_status.name, sizeof(s_status.name), "%s", ctx->rec.name);
    snprintf(s_status.msg, sizeof(s_status.msg), "Starting restore...");
    xSemaphoreGive(s_lock);

    if (xTaskCreate(restore_task, "bkp_rest", RLP_BKP_REST_STACK, ctx, 5, NULL) != pdPASS) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.restoring = false;
        s_status.last_err = ESP_ERR_NO_MEM;
        snprintf(s_status.msg, sizeof(s_status.msg), "Task start err");
        rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
        xSemaphoreGive(s_lock);
        free(ctx);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t rlp_launcher_bkp_start_restore_latest(void) {
    rlp_bkp_entry_t latest;
    if (!rlp_launcher_bkp_get_latest(&latest)) return ESP_ERR_NOT_FOUND;
    return rlp_launcher_bkp_start_restore(latest.name);
}

void rlp_launcher_bkp_get_status(rlp_bkp_status_t *out) {
    if (!out) return;
    if (!s_lock) {
        memset(out, 0, sizeof(*out));
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_lock);
}

bool rlp_launcher_bkp_is_busy(void) {
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool b = s_status.backing_up || s_status.restoring;
    xSemaphoreGive(s_lock);
    return b;
}

bool rlp_launcher_bkp_is_restoring(void) {
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool r = s_status.restoring;
    xSemaphoreGive(s_lock);
    return r;
}
