#include "app_manager/app_data.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "app_manager/app_install.h"
#include "app_manager/app_space.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include "storage_manager/launcher_backup.h"
#include "storage_manager/storage_manager.h"
#include "system_manager/system_manager.h"
#include "update_manager/update_manager.h"
#include "vault/card_file.h"
#include "vault/vault.h"

#define RLP_DATA_ROOT_DIR  "/sdcard/overseer"
#define RLP_DATA_DIR       "/sdcard/overseer/data"
#define RLP_DATA_CHUNK_SZ  4096U
#define RLP_DATA_NVS_LABEL "nvs"
#define RLP_DATA_TASK_STK  6144U

typedef enum {
    DATA_JOB_BACKUP = 0,
    DATA_JOB_RESTORE,
    DATA_JOB_CLEAR,
    DATA_JOB_RESIZE,
} data_job_kind_t;

typedef struct {
    data_job_kind_t kind;
    uint8_t         subtype;
    uint32_t        size;
} data_job_t;

static portMUX_TYPE      s_init_mux = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t s_lock = NULL;
static rlp_data_status_t s_status;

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

static void set_status(bool busy, uint8_t pct, esp_err_t err, const char *msg) {
    ensure_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.busy = busy;
    s_status.pct = pct;
    s_status.last_err = err;
    if (msg) snprintf(s_status.msg, sizeof(s_status.msg), "%.63s", msg);
    xSemaphoreGive(s_lock);
}

static void sanitize_token(const char *in, char *out, size_t cap) {
    size_t w = 0;
    if (in) {
        for (size_t i = 0; in[i] != '\0' && w + 1 < cap; ++i) {
            unsigned char c = (unsigned char)in[i];
            bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
            out[w++] = ok ? (char)c : '_';
        }
    }
    if (w == 0 && cap > 1) out[w++] = 'x';
    out[w] = '\0';
}

/* id: the sign of the key, or NULL for a copy that is not encrypted. */
static bool build_backup_path(const char *app_name, const char *label, const char *id, char *out, size_t cap) {
    char a[48], l[RLP_SPACE_LABEL_MAX + 1U];
    sanitize_token(app_name, a, sizeof(a));
    sanitize_token(label, l, sizeof(l));
    int n = snprintf(out, cap, "%s/%s-%s%s%s.bin%s", RLP_DATA_DIR, a, l, id ? "." : "", id ? id : "", id ? RLP_CF_END : "");
    return (n > 0 && (size_t)n < cap);
}

/* The key for files, if there is one that can be used now, and its sign. */
static bool own_key(uint8_t key[RLP_CF_KEY_LEN], char id[RLP_CF_ID_TEXT]) {
    return rlp_vault_on() && rlp_vault_file_key(key, false) == ESP_OK && rlp_cf_id_text(key, id);
}

/* The copy that fits. id: the sign of the own key, or NULL. Saving with the vault on removes the readable copy, so
 * if there is one, it is the newer one. */
static bool find_backup(const char *app_name, const rlp_space_data_t *d, bool tell, const char *id, char *path, size_t cap,
                        bool *sealed) {
    for (int s = 0; s <= (id ? 1 : 0); ++s) {
        struct stat st;
        if (!build_backup_path(app_name, d->label, s ? id : NULL, path, cap) || stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        const uint32_t want = s ? rlp_cf_sealed_size(d->size) : d->size;
        *sealed = s != 0;
        if ((uint64_t)st.st_size == want) return true;
        if (tell) {
            rlp_log_event(RLP_LOG_WARN, "data", "Skip restore %s: size %ld != %lu", d->label, (long)st.st_size,
                          (unsigned long)want);
        }
    }
    return false;
}

/* An encrypted copy that fits, whatever its key. */
static bool any_sealed(const char *app_name, const rlp_space_plan_t *plan) {
    DIR *dir = opendir(RLP_DATA_DIR);
    if (!dir) return false;
    static const char k_end[] = ".bin" RLP_CF_END;
    bool found = false;
    const struct dirent *e;
    while (!found && (e = readdir(dir)) != NULL) {
        rlp_space_data_t d;
        const size_t n = strlen(e->d_name), tail = 1U + (RLP_CF_ID_TEXT - 1U) + sizeof(k_end) - 1U;
        if (n <= tail || strcmp(e->d_name + n - (sizeof(k_end) - 1U), k_end) != 0) continue;
        for (uint8_t i = 0; !found && rlp_space_part(plan, i, &d); ++i) {
            char path[160], id[RLP_CF_ID_TEXT];
            struct stat st;
            memcpy(id, e->d_name + n - tail + 1U, sizeof(id) - 1U);
            id[sizeof(id) - 1U] = '\0';
            found = build_backup_path(app_name, d.label, id, path, sizeof(path)) &&
                    strcmp(path + sizeof(RLP_DATA_DIR), e->d_name) == 0 && stat(path, &st) == 0 &&
                    (uint64_t)st.st_size == rlp_cf_sealed_size(d.size);
        }
    }
    closedir(dir);
    return found;
}

static bool ensure_data_dir(void) {
    struct stat st;
    if (stat(RLP_DATA_ROOT_DIR, &st) != 0 && mkdir(RLP_DATA_ROOT_DIR, 0755) != 0) return false;
    if (stat(RLP_DATA_DIR, &st) != 0 && mkdir(RLP_DATA_DIR, 0755) != 0) return false;
    return true;
}

static esp_err_t erase_region_range(const esp_partition_t *reg, uint32_t offset, uint32_t size,
                                    bool report_pct) {
    const uint32_t step = 0x10000U;
    uint32_t done = 0;
    while (done < size) {
        uint32_t n = size - done;
        if (n > step) n = step;
        esp_err_t err = esp_partition_erase_range(reg, offset + done, n);
        if (err != ESP_OK) return err;
        done += n;
        if (report_pct) {
            set_status(true, (uint8_t)(((uint64_t)done * 100ULL) / size), ESP_OK, "Erasing data...");
        }
        vTaskDelay(1);
    }
    return ESP_OK;
}

/* Reads to the end, so an encrypted file is also checked for changes. */
static esp_err_t hash_file(const char *path, const uint8_t *key, uint8_t *buf, uint8_t out_sha[32]) {
    rlp_cfile_t *f;
    uint32_t size;
    esp_err_t err = rlp_cf_open(path, key, &f, &size);
    if (err != ESP_OK) return err;
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    size_t r;
    while ((err = rlp_cf_read(f, buf, &r)) == ESP_OK && r > 0) {
        mbedtls_sha256_update(&sha, buf, r);
    }
    rlp_cf_close(f);
    if (err != ESP_OK) {
        mbedtls_sha256_free(&sha);
        return err;
    }
    mbedtls_sha256_finish(&sha, out_sha);
    mbedtls_sha256_free(&sha);
    return ESP_OK;
}

static esp_err_t hash_flash(const esp_partition_t *reg, uint32_t off, uint32_t size,
                            uint8_t *buf, uint8_t out_sha[32]) {
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    uint32_t done = 0;
    while (done < size) {
        uint32_t n = size - done;
        if (n > RLP_DATA_CHUNK_SZ) n = RLP_DATA_CHUNK_SZ;
        esp_err_t err = esp_partition_read(reg, off + done, buf, n);
        if (err != ESP_OK) {
            mbedtls_sha256_free(&sha);
            return err;
        }
        mbedtls_sha256_update(&sha, buf, n);
        done += n;
    }
    mbedtls_sha256_finish(&sha, out_sha);
    mbedtls_sha256_free(&sha);
    return ESP_OK;
}

static uint8_t part_count(const rlp_space_plan_t *plan) {
    return (uint8_t)(plan->count + (plan->own_nvs ? 1U : 0U));
}

/* Synchronous backup used by both background task and app_install.c before replacing an app. */
esp_err_t rlp_data_backup_sync(const char *app_name, const rlp_space_plan_t *plan,
                               bool report_status, char *out_msg, size_t msg_cap) {
    if (!app_name || !app_name[0] || !plan || part_count(plan) == 0) return ESP_ERR_NOT_FOUND;
    if (!rlp_space_supported()) return ESP_ERR_NOT_SUPPORTED;
    if (!rlp_storage_sd_available()) return ESP_ERR_NOT_FOUND;
    const esp_partition_t *reg = rlp_space_region();
    if (!reg) return ESP_ERR_NOT_FOUND;
    if (!ensure_data_dir()) return ESP_FAIL;
    const bool sealed = rlp_vault_on();
    uint8_t key[RLP_CF_KEY_LEN], salt[RLP_CF_SALT_LEN];
    char id[RLP_CF_ID_TEXT];
    if (sealed) {
        esp_err_t ke = rlp_vault_file_key(key, true);
        if (ke == ESP_OK && !rlp_cf_id_text(key, id)) ke = ESP_FAIL;
        if (ke != ESP_OK) {
            if (out_msg && msg_cap > 0) snprintf(out_msg, msg_cap, "%s", rlp_vault_locked() ? "Open the vault first" : "Key for files is damaged");
            return ke;
        }
    }

    uint8_t *buf = (uint8_t *)malloc(RLP_DATA_CHUNK_SZ);
    char *path = (char *)malloc(160);
    char *tmp = (char *)malloc(168);
    if (!buf || !path || !tmp) {
        free(buf); free(path); free(tmp);
        mbedtls_platform_zeroize(key, sizeof(key));
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = ESP_OK;
    const uint8_t parts = part_count(plan);
    rlp_space_data_t part, *d = &part;
    for (uint8_t i = 0; rlp_space_part(plan, i, d); ++i) {
        if (!build_backup_path(app_name, d->label, sealed ? id : NULL, path, 160)) {
            err = ESP_ERR_INVALID_SIZE;
            break;
        }
        snprintf(tmp, 168, "%s.part", path);
        rlp_cfile_t *f;
        if (sealed) err = rlp_vault_random(salt, sizeof(salt));
        if (err == ESP_OK) err = rlp_cf_create(tmp, sealed ? key : NULL, salt, &f);
        if (err != ESP_OK) break;

        mbedtls_sha256_context sha;
        mbedtls_sha256_init(&sha);
        mbedtls_sha256_starts(&sha, 0);
        uint32_t done = 0;
        while (done < d->size) {
            uint32_t n = d->size - done;
            if (n > RLP_DATA_CHUNK_SZ) n = RLP_DATA_CHUNK_SZ;
            err = esp_partition_read(reg, d->offset + done, buf, n);
            if (err != ESP_OK) break;
            mbedtls_sha256_update(&sha, buf, n);
            done += n;
            err = rlp_cf_write(f, buf, n, done == d->size);
            if (err != ESP_OK) break;
            if (report_status && d->size > 0) {
                uint8_t pct = (uint8_t)(((uint64_t)i * 100ULL + ((uint64_t)done * 100ULL) / d->size) / parts);
                set_status(true, pct > 95 ? 95 : pct, ESP_OK, "Saving app data...");
            }
        }
        uint8_t flash_sha[32] = {0}, file_sha[32] = {0};
        mbedtls_sha256_finish(&sha, flash_sha);
        mbedtls_sha256_free(&sha);
        if (rlp_cf_close(f) != ESP_OK || err != ESP_OK) {
            unlink(tmp);
            err = ESP_FAIL;
            break;
        }
        err = hash_file(tmp, sealed ? key : NULL, buf, file_sha);
        if (err != ESP_OK || memcmp(flash_sha, file_sha, 32) != 0) {
            unlink(tmp);
            err = ESP_ERR_INVALID_CRC;
            break;
        }
        unlink(path);
        if (rename(tmp, path) != 0) {
            unlink(tmp);
            err = ESP_FAIL;
            break;
        }
        /* An older readable copy goes. Encrypted ones stay: their key is on the owner's paper, and they may be
         * all that is left from before a reset. */
        struct stat st;
        if (sealed && build_backup_path(app_name, d->label, NULL, path, 160) && stat(path, &st) == 0 &&
            !rlp_sys_shred_file(path)) {
            rlp_log_event(RLP_LOG_WARN, "data", "Older copy of %s stays on the card", d->label);
        }
    }
    mbedtls_platform_zeroize(key, sizeof(key));

    free(buf);
    free(path);
    free(tmp);
    if (out_msg && msg_cap > 0) {
        snprintf(out_msg, msg_cap, "%s",
                 err == ESP_OK ? "Data saved" : "Data backup failed");
    }
    return err;
}

static esp_err_t restore_parts(const char *app_name, const rlp_space_plan_t *plan, const char *only,
                               bool report_status, uint8_t *out_restored,
                               char *out_msg, size_t msg_cap) {
    if (out_restored) *out_restored = 0;
    if (!app_name || !app_name[0] || !plan || part_count(plan) == 0) return ESP_ERR_NOT_FOUND;
    if (!rlp_space_supported()) return ESP_ERR_NOT_SUPPORTED;
    if (!rlp_storage_sd_available()) return ESP_ERR_NOT_FOUND;
    const esp_partition_t *reg = rlp_space_region();
    if (!reg) return ESP_ERR_NOT_FOUND;

    uint8_t *buf = (uint8_t *)malloc(RLP_DATA_CHUNK_SZ);
    char *path = (char *)malloc(160);
    if (!buf || !path) {
        free(buf); free(path);
        return ESP_ERR_NO_MEM;
    }

    uint8_t restored = 0;
    uint8_t key[RLP_CF_KEY_LEN];
    char id[RLP_CF_ID_TEXT];
    const bool have_key = own_key(key, id);
    bool sealed = false;
    esp_err_t err = ESP_OK;
    const uint8_t parts = part_count(plan);
    rlp_space_data_t part, *d = &part;
    for (uint8_t i = 0; rlp_space_part(plan, i, d); ++i) {
        if (only && strcmp(only, d->label) != 0) continue;
        if (!find_backup(app_name, d, true, have_key ? id : NULL, path, 160, &sealed)) continue;
        /* The card must be readable to the end before the data in flash goes away. */
        uint8_t src_sha[32];
        err = hash_file(path, sealed ? key : NULL, buf, src_sha);
        if (err == ESP_OK) err = erase_region_range(reg, d->offset, d->size, false);
        if (err != ESP_OK) break;

        rlp_cfile_t *f;
        uint32_t size;
        err = rlp_cf_open(path, sealed ? key : NULL, &f, &size);
        if (err != ESP_OK) break;
        mbedtls_sha256_context sha;
        mbedtls_sha256_init(&sha);
        mbedtls_sha256_starts(&sha, 0);
        uint32_t done = 0;
        while (done < d->size) {
            size_t n;
            err = rlp_cf_read(f, buf, &n);
            if (err == ESP_OK && (n == 0U || n > d->size - done)) err = ESP_FAIL;
            if (err != ESP_OK) break;
            err = esp_partition_write(reg, d->offset + done, buf, n);
            if (err != ESP_OK) break;
            mbedtls_sha256_update(&sha, buf, n);
            done += n;
            if (report_status && d->size > 0) {
                uint8_t pct = (uint8_t)(((uint64_t)i * 100ULL + ((uint64_t)done * 100ULL) / d->size) / parts);
                set_status(true, pct > 95 ? 95 : pct, ESP_OK, "Restoring app data...");
            }
        }
        rlp_cf_close(f);
        uint8_t file_sha[32] = {0}, flash_sha[32] = {0};
        mbedtls_sha256_finish(&sha, file_sha);
        mbedtls_sha256_free(&sha);
        if (err != ESP_OK) break;

        err = hash_flash(reg, d->offset, d->size, buf, flash_sha);
        if (err != ESP_OK || memcmp(file_sha, flash_sha, 32) != 0 ||
            memcmp(src_sha, flash_sha, 32) != 0) {
            err = ESP_ERR_INVALID_CRC;
            break;
        }
        restored++;
    }

    mbedtls_platform_zeroize(key, sizeof(key));
    free(buf);
    free(path);
    if (out_restored) *out_restored = restored;
    if (out_msg && msg_cap > 0) {
        snprintf(out_msg, msg_cap, "%s", err != ESP_OK                ? "Data restore failed"
                                         : restored > 0               ? "Data restored"
                                         : !any_sealed(app_name, plan) ? "No matching backup"
                                         : rlp_vault_locked()         ? "Open the vault first"
                                                                      : "Other key: enter its code in the vault");
    }
    return (err == ESP_OK && restored == 0) ? ESP_ERR_NOT_FOUND : err;
}

esp_err_t rlp_data_restore_sync(const char *app_name, const rlp_space_plan_t *plan,
                                bool report_status, uint8_t *out_restored,
                                char *out_msg, size_t msg_cap) {
    return restore_parts(app_name, plan, NULL, report_status, out_restored, out_msg, msg_cap);
}

/* Settings only: used when the app brings its own data files. */
esp_err_t rlp_data_restore_nvs_sync(const char *app_name) {
    rlp_space_plan_t plan;
    rlp_space_current(&plan);
    if (!plan.own_nvs) return ESP_ERR_NOT_FOUND;
    return restore_parts(app_name, &plan, RLP_DATA_NVS_LABEL, false, NULL, NULL, 0);
}

static bool opens_now(const char *app_name, const rlp_space_plan_t *plan) {
    char path[160], id[RLP_CF_ID_TEXT];
    uint8_t key[RLP_CF_KEY_LEN];
    const bool have_key = own_key(key, id);
    mbedtls_platform_zeroize(key, sizeof(key));
    rlp_space_data_t d;
    bool sealed;
    for (uint8_t i = 0; rlp_space_part(plan, i, &d); ++i) {
        if (find_backup(app_name, &d, false, have_key ? id : NULL, path, sizeof(path), &sealed)) return true;
    }
    return false;
}

bool rlp_data_has_backup_for(const char *app_name, const rlp_space_plan_t *plan) {
    if (!app_name || !app_name[0] || !plan || part_count(plan) == 0) return false;
    if (!rlp_storage_sd_available()) return false;
    return opens_now(app_name, plan) || any_sealed(app_name, plan);
}

/* The only copies of this app's data on the card are encrypted, and they cannot be opened now: the vault is locked,
 * or they were made with another key. */
bool rlp_data_closed(const char *app_name, const rlp_space_plan_t *plan) {
    return rlp_data_has_backup_for(app_name, plan) && !opens_now(app_name, plan);
}

bool rlp_data_has_backup(void) {
    if (!rlp_space_supported()) return false;
    char name[64];
    if (!rlp_inst_app_name(name, sizeof(name))) return false;
    rlp_space_plan_t plan;
    rlp_space_current(&plan);
    return rlp_data_has_backup_for(name, &plan);
}

static void data_task(void *arg) {
    data_job_t *job = (data_job_t *)arg;
    esp_err_t err = ESP_OK;
    char msg[64] = "Done";

    char app_name[64] = {0};
    rlp_space_plan_t plan;
    rlp_space_current(&plan);

    if (job->kind == DATA_JOB_BACKUP) {
        if (!rlp_inst_app_name(app_name, sizeof(app_name))) {
            err = ESP_ERR_NOT_FOUND;
            snprintf(msg, sizeof(msg), "No app installed");
        } else {
            err = rlp_data_backup_sync(app_name, &plan, true, msg, sizeof(msg));
        }
    } else if (job->kind == DATA_JOB_RESTORE) {
        if (!rlp_inst_app_name(app_name, sizeof(app_name))) {
            err = ESP_ERR_NOT_FOUND;
            snprintf(msg, sizeof(msg), "No app installed");
        } else {
            err = rlp_data_restore_sync(app_name, &plan, true, NULL, msg, sizeof(msg));
        }
    } else if (job->kind == DATA_JOB_CLEAR) {
        const esp_partition_t *reg = rlp_space_region();
        rlp_space_data_t d;
        if (!reg || part_count(&plan) == 0) {
            err = ESP_ERR_NOT_FOUND;
            snprintf(msg, sizeof(msg), "This app has no data area");
        }
        for (uint8_t i = 0; err == ESP_OK && rlp_space_part(&plan, i, &d); ++i) {
            err = erase_region_range(reg, d.offset, d.size, true);
        }
        if (part_count(&plan) > 0) snprintf(msg, sizeof(msg), "%s", err == ESP_OK ? "App data cleared" : "Clearing failed");
    } else if (job->kind == DATA_JOB_RESIZE) {
        const rlp_ota_status_t *ota = rlp_update_get_status();
        const esp_partition_t *reg = rlp_space_region();
        if (plan.wide) {
            err = ESP_ERR_NOT_SUPPORTED;
            snprintf(msg, sizeof(msg), "Fixed for large apps");
        } else if (!rlp_space_supported() || !reg) {
            err = ESP_ERR_NOT_SUPPORTED;
            snprintf(msg, sizeof(msg), "Not supported on layout");
        } else if (!ota->alt_img_valid || ota->alt_used_bytes == 0) {
            err = ESP_ERR_INVALID_STATE;
            snprintf(msg, sizeof(msg), "No app installed");
        } else {
            rlp_space_plan_t np;
            memset(&np, 0, sizeof(np));
            np.own_nvs = plan.own_nvs; /* Its place does not change */
            if (job->subtype != 0) {
                if (job->subtype != 0x81U && job->subtype != 0x82U && job->subtype != 0x83U) {
                    err = ESP_ERR_INVALID_ARG;
                    snprintf(msg, sizeof(msg), "Bad partition type");
                } else {
                    const char *lbl = (job->subtype == 0x81U) ? "fat"
                                    : (job->subtype == 0x83U) ? "littlefs" : "spiffs";
                    np.count = 1;
                    snprintf(np.data[0].label, sizeof(np.data[0].label), "%s", lbl);
                    np.data[0].subtype = job->subtype;
                    np.data[0].size = job->size;
                    np.data[0].has_content = false;
                }
            }
            if (err == ESP_OK) {
                rlp_space_err_t pe = rlp_space_plan(ota->alt_used_bytes, &np);
                if (pe != RLP_SPACE_OK) {
                    err = ESP_ERR_INVALID_SIZE;
                    snprintf(msg, sizeof(msg), "%s",
                             pe == RLP_SPACE_APP_TOO_BIG ? "App too large" : "Not enough room");
                } else {
                    err = rlp_space_apply(&np);
                    if (err == ESP_OK && np.count == 1) {
                        err = erase_region_range(reg, np.data[0].offset, np.data[0].size, true);
                    }
                    snprintf(msg, sizeof(msg), "%s", err == ESP_OK ? "Partition updated" : "Resize failed");
                }
            }
        }
    }

    if (err != ESP_OK && strcmp(msg, "Done") == 0) snprintf(msg, sizeof(msg), "This app has no data area");
    rlp_log_event(err == ESP_OK ? RLP_LOG_INFO : RLP_LOG_WARN, "data",
                  "Data job %d: %s", (int)job->kind, msg);
    set_status(false, err == ESP_OK ? 100 : 0, err, msg);
    rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
    free(job);
    vTaskDelete(NULL);
}

static esp_err_t start_data_job(data_job_kind_t kind, uint8_t subtype, uint32_t size) {
    ensure_lock();
    if (!rlp_space_supported()) return ESP_ERR_NOT_SUPPORTED;
    if (!rlp_launcher_bkp_yield() || !rlp_update_claim_op(RLP_FLASH_OP_SD_INSTALL)) {
        return ESP_ERR_INVALID_STATE;
    }
    data_job_t *job = (data_job_t *)calloc(1, sizeof(*job));
    if (!job) {
        rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
        return ESP_ERR_NO_MEM;
    }
    job->kind = kind;
    job->subtype = subtype;
    job->size = size;
    set_status(true, 0, ESP_OK, "Starting...");
    if (xTaskCreate(data_task, "app_data", RLP_DATA_TASK_STK, job, 4, NULL) != pdPASS) {
        set_status(false, 0, ESP_ERR_NO_MEM, "Task start err");
        rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
        free(job);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t rlp_data_start_backup(void) {
    if (!rlp_storage_sd_available()) return ESP_ERR_NOT_FOUND;
    return start_data_job(DATA_JOB_BACKUP, 0, 0);
}

esp_err_t rlp_data_start_restore(void) {
    if (!rlp_storage_sd_available()) return ESP_ERR_NOT_FOUND;
    return start_data_job(DATA_JOB_RESTORE, 0, 0);
}

esp_err_t rlp_data_start_clear(void) {
    return start_data_job(DATA_JOB_CLEAR, 0, 0);
}

esp_err_t rlp_data_start_resize(uint8_t subtype, uint32_t size) {
    return start_data_job(DATA_JOB_RESIZE, subtype, size);
}

void rlp_data_get_status(rlp_data_status_t *out) {
    if (!out) return;
    ensure_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_lock);
}
