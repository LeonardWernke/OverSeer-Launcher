#include "update_manager/update_manager.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_manager/app_space.h"
#include "app_manager/app_wide.h"
#include "board.h"
#include "bootloader_common.h"
#include "configuration_manager/configuration_manager.h"
#include "display/ili9341_driver.h"
#include "app_manager/app_prefs.h"
#include "esp_app_desc.h"
#include "esp_bootloader_desc.h"
#include "esp_flash.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hardware_manager/hardware_manager.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "rlp_brand.h"
#include "rlp_version.h"
#include "soc/rtc_cntl_reg.h"
#include "spi_flash_mmap.h"
#include "storage_manager/launcher_backup_logic.h"
#include "storage_manager/storage_manager.h"
#include "system_manager/destruct.h"
#include "update_manager/ota_txn.h"
#include "vault/vault_board.h"

#define RLP_UPDATE_HIST_PATH      "/storage/update_hist.log"
#define RLP_UPDATE_HIST_MAX_BYTES 8192U
/* Note from the bootloader (bootloader_components/launcher_return) */
#define RLP_APP_NOTE_REG          RTC_CNTL_STORE0_REG
#define RLP_APP_NOTE_STOPPED      0xC8000000U
#if CONFIG_IDF_TARGET_ESP32
/* Written by the monitor (monitor/monitor.c): the user ended the app, it did not crash */
#define RLP_APP_ASKED_BACK        (*(volatile uint32_t *)0x50001FC0U)
#define RLP_APP_ASKED_MARK        0x4B434142U
#endif
#define RLP_STAGE_NVS_NS          "rlp_stage"
#define RLP_STAGE_NVS_KEY         "dirty_addr"
#define RLP_MH_NVS_KEY_ATT        "mh_att"
#define RLP_MH_NVS_KEY_SHA        "mh_sha"
#define RLP_MOVE_HOME_CHUNK_SIZE  4096U
#define RLP_MOVE_HOME_ERASE_SIZE  0x10000U /* The flash erases 64 KB at once much faster than 16 times 4 KB */

static rlp_fw_meta_t    s_meta;
static rlp_ota_status_t s_status;
static esp_ota_handle_t s_stage_handle = 0;
static const esp_partition_t *s_stage_part = NULL;
static bool s_staging = false;
static portMUX_TYPE s_op_mux = portMUX_INITIALIZER_UNLOCKED;
static rlp_flash_op_t s_active_op = RLP_FLASH_OP_NONE;

static void bytes_to_hex(const uint8_t *in, size_t len, char *out) {
    static const char kHex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; ++i) {
        out[i * 2]     = kHex[(in[i] >> 4) & 0x0F];
        out[i * 2 + 1] = kHex[in[i] & 0x0F];
    }
    out[len * 2] = '\0';
}

static bool verify_partition_image(const esp_partition_t *p, uint32_t *out_len) {
    if (!p) return false;
    esp_partition_pos_t pos = { .offset = p->address, .size = p->size };
    esp_image_metadata_t meta = {0};
    bool ok = (esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &pos, &meta) == ESP_OK);
    if (ok && out_len) *out_len = meta.image_len;
    return ok;
}

/*
 * A slot being written holds an image whose signature is not checked yet. Its address is kept in
 * NVS until the checks pass, so a power loss cannot leave an unchecked image that can be started.
 */
static esp_err_t set_stage_dirty(uint32_t addr) {
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_STAGE_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u32(h, RLP_STAGE_NVS_KEY, addr);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static uint32_t get_stage_dirty(void) {
    nvs_handle_t h = 0;
    uint32_t addr = 0;
    if (nvs_open(RLP_STAGE_NVS_NS, NVS_READONLY, &h) != ESP_OK) return 0;
    if (nvs_get_u32(h, RLP_STAGE_NVS_KEY, &addr) != ESP_OK) addr = 0;
    nvs_close(h);
    return addr;
}

static uint32_t load_move_home_attempts(const uint8_t elf_sha[32]) {
    if (!elf_sha) return 0;
    nvs_handle_t h = 0;
    if (nvs_open(RLP_STAGE_NVS_NS, NVS_READONLY, &h) != ESP_OK) return 0;
    uint8_t saved_sha[32] = {0};
    size_t sz = sizeof(saved_sha);
    uint32_t att = 0;
    if (nvs_get_blob(h, RLP_MH_NVS_KEY_SHA, saved_sha, &sz) == ESP_OK &&
        sz == sizeof(saved_sha) &&
        memcmp(saved_sha, elf_sha, sizeof(saved_sha)) == 0) {
        if (nvs_get_u32(h, RLP_MH_NVS_KEY_ATT, &att) != ESP_OK) att = 0;
    }
    nvs_close(h);
    return att;
}

static esp_err_t save_move_home_attempts(const uint8_t elf_sha[32], uint32_t att) {
    if (!elf_sha) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_STAGE_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, RLP_MH_NVS_KEY_SHA, elf_sha, 32);
    if (err == ESP_OK) err = nvs_set_u32(h, RLP_MH_NVS_KEY_ATT, att);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static esp_err_t hash_partition_range(const esp_partition_t *part, uint32_t len,
                                      uint8_t *buf, uint32_t buf_sz,
                                      uint8_t out_sha[32],
                                      rlp_move_home_progress_cb_t cb,
                                      uint8_t pct_start, uint8_t pct_span,
                                      const char *msg) {
    if (!part || !buf || buf_sz == 0 || len == 0 || len > part->size) {
        return ESP_ERR_INVALID_ARG;
    }
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    uint32_t off = 0;
    uint8_t last_pct = 255;
    while (off < len) {
        uint32_t n = len - off;
        if (n > buf_sz) n = buf_sz;
        esp_err_t err = esp_partition_read(part, off, buf, n);
        if (err != ESP_OK) {
            mbedtls_sha256_free(&sha);
            return err;
        }
        mbedtls_sha256_update(&sha, buf, n);
        off += n;
        if (cb) {
            uint8_t pct = (uint8_t)(pct_start + (((uint64_t)off * pct_span) / len));
            if (pct != last_pct) {
                last_pct = pct;
                cb(pct, msg);
            }
        }
    }
    mbedtls_sha256_finish(&sha, out_sha);
    mbedtls_sha256_free(&sha);
    return ESP_OK;
}

bool rlp_update_is_launcher_name(const char *name) {
    if (!name || name[0] == '\0') return false;
    return strcmp(name, RLP_BRAND_PROJECT) == 0 ||
           strcmp(name, RLP_BRAND_PROJECT_V1) == 0;
}

static const esp_partition_t *get_alt_stage_part(void) {
    if (rlp_space_supported()) {
        const esp_partition_t *sp = rlp_space_region();
        if (sp) return sp;
    }
    if (s_status.home_layout) {
        return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, NULL);
    }
    return esp_ota_get_next_update_partition(NULL);
}

static void refresh_alt_slot_status(void) {
    const esp_partition_t *alt = rlp_space_supported()
        ? rlp_space_region()
        : esp_ota_get_next_update_partition(NULL);
    s_status.alt_slot[0] = '\0';
    s_status.alt_name[0] = '\0';
    s_status.alt_version[0] = '\0';
    s_status.alt_size_bytes = 0;
    s_status.alt_used_bytes = 0;
    s_status.alt_img_valid = false;
    if (!alt) return;

    ldr_desc_t big;
    if (rlp_wide_app(&big)) {
        /* Its parts are on the card and in flash. The loader and the bootloader check them. */
        rlp_space_plan_t plan;
        rlp_space_current(&plan);
        snprintf(s_status.alt_slot, sizeof(s_status.alt_slot), "SD+flash");
        snprintf(s_status.alt_name, sizeof(s_status.alt_name), "%s", big.app_name);
        snprintf(s_status.alt_version, sizeof(s_status.alt_version), "%s", big.app_version);
        s_status.alt_size_bytes = plan.app_size;
        s_status.alt_used_bytes = big.app_len;
        s_status.alt_img_valid = true;
        return;
    }

    snprintf(s_status.alt_slot, sizeof(s_status.alt_slot), "%s", alt->label);
    s_status.alt_size_bytes = alt->size;
    s_status.alt_img_valid = verify_partition_image(alt, &s_status.alt_used_bytes);
    if (s_status.alt_img_valid) {
        esp_app_desc_t alt_desc = {0};
        if (esp_ota_get_partition_description(alt, &alt_desc) == ESP_OK) {
            snprintf(s_status.alt_version, sizeof(s_status.alt_version), "%.31s", alt_desc.version);
            snprintf(s_status.alt_name, sizeof(s_status.alt_name), "%.31s", alt_desc.project_name);
        }
    }
}

void rlp_update_record_history(const char *line) {
    if (!line || line[0] == '\0') return;
    rlp_storage_append_line(RLP_UPDATE_HIST_PATH, line, RLP_UPDATE_HIST_MAX_BYTES);
}

bool rlp_update_claim_op(rlp_flash_op_t op) {
    if (op == RLP_FLASH_OP_NONE) return false;
    bool ok = false;
    portENTER_CRITICAL(&s_op_mux);
    if (s_active_op == RLP_FLASH_OP_NONE) {
        s_active_op = op;
        ok = true;
    }
    portEXIT_CRITICAL(&s_op_mux);
    return ok;
}

void rlp_update_release_op(rlp_flash_op_t op) {
    portENTER_CRITICAL(&s_op_mux);
    if (s_active_op == op) {
        s_active_op = RLP_FLASH_OP_NONE;
    }
    portEXIT_CRITICAL(&s_op_mux);
}

rlp_flash_op_t rlp_update_get_active_op(void) {
    rlp_flash_op_t op;
    portENTER_CRITICAL(&s_op_mux);
    op = s_active_op;
    portEXIT_CRITICAL(&s_op_mux);
    return op;
}

esp_err_t rlp_update_init(void) {
    memset(&s_meta, 0, sizeof(s_meta));
    memset(&s_status, 0, sizeof(s_status));

    const esp_app_desc_t *desc = esp_app_get_description();
    snprintf(s_meta.version, sizeof(s_meta.version), "%s", RLP_FW_VERSION);
    s_meta.build_number = RLP_FW_BUILD_NUM;
    snprintf(s_meta.build_date, sizeof(s_meta.build_date), "%s", desc ? desc->date : __DATE__);
    snprintf(s_meta.hw_id, sizeof(s_meta.hw_id), "%s", RLP_HW_COMPAT_ID);
    snprintf(s_meta.channel, sizeof(s_meta.channel), "%s", RLP_FW_CHANNEL);
    s_meta.min_bootloader_major = RLP_MIN_BOOTLOADER_MAJOR;
    if (desc) {
        bytes_to_hex(desc->app_elf_sha256, 8, s_meta.sha256_prefix);
    }

    /* Validate required partition layout */
    const esp_partition_t *p_nvs  = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, NULL);
    const esp_partition_t *p_otad = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
    const esp_partition_t *p_ota0 = esp_partition_find_first(ESP_PARTITION_TYPE_APP,  ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    const esp_partition_t *p_ota1 = esp_partition_find_first(ESP_PARTITION_TYPE_APP,  ESP_PARTITION_SUBTYPE_APP_OTA_1, NULL);
    const esp_partition_t *p_stor = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "seerfs");
    s_status.partition_table_ok = (p_nvs && p_otad && p_ota0 && p_ota1 && p_stor);

    /* Inspect running & alternate OTA slots */
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);

    if (p_ota0 && p_ota1) {
        s_status.home_layout = rlp_layout_is_home(p_ota0->size, p_ota1->size);
    }
    if (rlp_space_supported() && p_ota0) {
        s_status.home_layout = true;
        s_status.max_launcher_bytes = p_ota0->size;
        s_status.max_app_bytes = RLP_SPACE_SIZE;
        s_status.running_in_ota1 = (running && p_ota1 && running->address == p_ota1->address);
    } else if (s_status.home_layout && p_ota0 && p_ota1) {
        s_status.max_launcher_bytes = p_ota0->size;
        s_status.max_app_bytes = p_ota1->size;
        s_status.running_in_ota1 = (running && running->address == p_ota1->address);
    } else {
        uint32_t eq_sz = other ? other->size : (p_ota0 ? p_ota0->size : 0U);
        s_status.max_launcher_bytes = eq_sz;
        s_status.max_app_bytes = eq_sz;
        s_status.running_in_ota1 = (running && p_ota1 && running->address == p_ota1->address);
    }
    /* The home slot holds only the launcher, so it may be fuller than an equal-size slot. */
    s_status.active_warn_pct = s_status.home_layout ? 95U : 75U;

    if (running) {
        snprintf(s_status.active_slot, sizeof(s_status.active_slot), "%s", running->label);
        if (desc) {
            snprintf(s_status.active_name, sizeof(s_status.active_name), "%.31s", desc->project_name);
        }
        s_status.active_size_bytes = running->size;
        s_status.running_img_valid = verify_partition_image(running, &s_status.active_used_bytes);
        if (s_status.active_size_bytes > 0) {
            s_status.active_used_pct = (uint8_t)(((uint64_t)s_status.active_used_bytes * 100ULL) / s_status.active_size_bytes);
        }
        esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
        if (esp_ota_get_state_partition(running, &st) == ESP_OK) {
            s_status.pending_verify = (st == ESP_OTA_IMG_PENDING_VERIFY);
        }
    }

    if (s_status.home_layout && s_status.running_in_ota1 && desc && p_ota0) {
        s_status.move_home_attempts = load_move_home_attempts(desc->app_elf_sha256);
        s_status.move_home_needed = (rlp_move_home_decide(
            true, 1U, s_status.pending_verify, s_status.move_home_attempts,
            s_status.active_used_bytes, p_ota0->size) == RLP_MOVE_HOME_DO_MOVE);
    }

    uint32_t dirty = get_stage_dirty();
    if (dirty != 0 && other && other != running && other->address == dirty) {
        if (s_status.home_layout && s_status.running_in_ota1 && s_status.pending_verify) {
            rlp_log_event(RLP_LOG_WARN, "upd", "Skipping dirty erase of %s while PENDING_VERIFY", other->label);
            refresh_alt_slot_status();
        } else {
            rlp_log_event(RLP_LOG_WARN, "upd", "Unfinished install in %s: erasing it", other->label);
            rlp_update_invalidate_alt_slot();
        }
    } else {
        refresh_alt_slot_status();
    }

    esp_bootloader_desc_t bld = {0};
    s_status.return_supported = (esp_ota_get_bootloader_description(NULL, &bld) == ESP_OK &&
                                 bld.version >= 2U);
    s_status.crash_guard = s_status.return_supported && bld.version >= 4U;
    s_status.reset_mode_ok = s_status.return_supported && bld.version >= 5U;
    s_status.app_crashed = s_status.crash_guard && REG_READ(RLP_APP_NOTE_REG) == RLP_APP_NOTE_STOPPED;
#if CONFIG_IDF_TARGET_ESP32
    if (s_status.app_crashed && RLP_APP_ASKED_BACK == RLP_APP_ASKED_MARK) {
        s_status.app_crashed = false;
        rlp_log_event(RLP_LOG_INFO, "upd", "The app was ended by the monitor");
    }
    RLP_APP_ASKED_BACK = 0;
#endif
    const uint32_t note = REG_READ(RLP_APP_NOTE_REG);
    s_status.cold_start = esp_reset_reason() == ESP_RST_POWERON || note == LDR_NOTE_COLD;
    if ((note & 0xFFFFFF00U) == LDR_NOTE_FAILED) {
        s_status.load_err = (uint8_t)note;
        rlp_log_event(RLP_LOG_WARN, "upd", "The loader did not start the app (error %u)", (unsigned)s_status.load_err);
    }
    if (s_status.crash_guard) REG_WRITE(RLP_APP_NOTE_REG, 0);
    if (s_status.app_crashed) {
        rlp_log_event(RLP_LOG_WARN, "upd", "The app in %s kept crashing and was stopped", s_status.alt_slot);
    }

    rlp_compat_result_t self_compat = rlp_check_compatibility(&s_meta, RLP_HW_COMPAT_ID, RLP_BOOTLOADER_MAJOR);
    rlp_log_event((s_status.partition_table_ok && s_status.active_used_pct < s_status.active_warn_pct) ? RLP_LOG_INFO : RLP_LOG_WARN,
                  "upd", "v%s b%lu sha=%s slot=%s(%u%%) alt=%s(%s) blret=%u part=%s compat=%s",
                  s_meta.version, (unsigned long)s_meta.build_number, s_meta.sha256_prefix,
                  s_status.active_slot, (unsigned)s_status.active_used_pct, s_status.alt_slot,
                  s_status.alt_img_valid ? s_status.alt_version : "empty",
                  (unsigned)s_status.return_supported,
                  s_status.partition_table_ok ? "OK" : "FAIL",
                  rlp_compat_str(self_compat));

    if (s_status.pending_verify) {
        rlp_log_event(RLP_LOG_WARN, "upd", "Image is PENDING_VERIFY - awaiting health confirmation");
    }
    return (s_status.partition_table_ok && s_status.running_img_valid && self_compat == RLP_COMPAT_OK)
               ? ESP_OK : ESP_FAIL;
}

const rlp_fw_meta_t *rlp_update_get_meta(void) {
    return &s_meta;
}

const rlp_ota_status_t *rlp_update_get_status(void) {
    return &s_status;
}

void rlp_update_mark_healthy(void) {
    if (s_status.pending_verify) {
        esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
        if (err == ESP_OK) {
            s_status.pending_verify = false;
            rlp_txn_commit_boot_ok();
            if (s_status.home_layout && s_status.running_in_ota1) {
                const esp_partition_t *p_ota0 = esp_partition_find_first(
                    ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
                s_status.move_home_needed = (p_ota0 && rlp_move_home_decide(
                    true, 1U, false, s_status.move_home_attempts,
                    s_status.active_used_bytes, p_ota0->size) == RLP_MOVE_HOME_DO_MOVE);
            }
            rlp_log_event(RLP_LOG_INFO, "upd", "Marked running OTA image VALID (rollback cancelled)");
        } else {
            rlp_log_event(RLP_LOG_ERR, "upd", "Failed to mark image valid: %s", esp_err_to_name(err));
        }
    }
    if (!s_status.pending_verify && s_status.home_layout && !s_status.running_in_ota1) {
        const esp_app_desc_t *desc = esp_app_get_description();
        if (desc && load_move_home_attempts(desc->app_elf_sha256) != 0U) {
            save_move_home_attempts(desc->app_elf_sha256, 0U);
        }
    }
}

esp_err_t rlp_update_get_running_sha256(uint8_t out_sha256[32], uint32_t *out_len) {
    if (!out_sha256) return ESP_ERR_INVALID_ARG;
    const esp_partition_t *running = esp_ota_get_running_partition();
    uint32_t img_len = 0;
    if (!running || !verify_partition_image(running, &img_len) || img_len == 0) {
        return ESP_ERR_IMAGE_INVALID;
    }
    uint8_t *buf = (uint8_t *)malloc(RLP_MOVE_HOME_CHUNK_SIZE);
    if (!buf) return ESP_ERR_NO_MEM;
    esp_err_t err = hash_partition_range(running, img_len, buf, RLP_MOVE_HOME_CHUNK_SIZE,
                                         out_sha256, NULL, 0, 0, NULL);
    free(buf);
    if (err == ESP_OK && out_len) *out_len = img_len;
    return err;
}

esp_err_t rlp_update_move_home(rlp_move_home_progress_cb_t cb) {
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *p_ota0 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    const esp_partition_t *p_ota1 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, NULL);
    if (!running || !p_ota0 || !p_ota1) return ESP_ERR_NOT_FOUND;

    bool is_home = rlp_layout_is_home(p_ota0->size, p_ota1->size);
    uint8_t running_slot = (running->address == p_ota1->address) ? 1U : 0U;

    /* Re-read otadata state directly so ota_0 can never be erased while pending_verify is set. */
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    bool pending = s_status.pending_verify;
    if (esp_ota_get_state_partition(running, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        pending = true;
    }

    uint32_t img_len = 0;
    if (!verify_partition_image(running, &img_len)) {
        return ESP_ERR_IMAGE_INVALID;
    }
    const esp_app_desc_t *desc = esp_app_get_description();
    if (!desc) return ESP_FAIL;

    uint32_t attempts = load_move_home_attempts(desc->app_elf_sha256);
    rlp_move_home_decision_t dec = rlp_move_home_decide(
        is_home, running_slot, pending, attempts, img_len, p_ota0->size);
    if (dec != RLP_MOVE_HOME_DO_MOVE) {
        if (dec == RLP_MOVE_HOME_MAX_ATTEMPTS) {
            rlp_log_event(RLP_LOG_WARN, "upd",
                          "Move home reached %lu attempts; staying in ota_1",
                          (unsigned long)attempts);
            return ESP_ERR_INVALID_STATE;
        }
        if (dec == RLP_MOVE_HOME_TOO_BIG) {
            rlp_log_event(RLP_LOG_ERR, "upd",
                          "Move home refused: image %lu B > ota_0 %lu B",
                          (unsigned long)img_len, (unsigned long)p_ota0->size);
            return ESP_ERR_INVALID_SIZE;
        }
        return ESP_OK;
    }

    if (s_staging || !rlp_update_claim_op(RLP_FLASH_OP_MOVE_HOME)) {
        rlp_log_event(RLP_LOG_WARN, "upd", "Move home deferred: other operation active");
        return ESP_ERR_INVALID_STATE;
    }

    /* Count this attempt before erasing ota_0 so power loss still respects the 3-try limit. */
    attempts++;
    s_status.move_home_attempts = attempts;
    esp_err_t err = save_move_home_attempts(desc->app_elf_sha256, attempts);
    if (err != ESP_OK) {
        rlp_update_release_op(RLP_FLASH_OP_MOVE_HOME);
        return err;
    }

    uint8_t *buf = (uint8_t *)malloc(RLP_MOVE_HOME_CHUNK_SIZE);
    if (!buf) {
        rlp_update_release_op(RLP_FLASH_OP_MOVE_HOME);
        return ESP_ERR_NO_MEM;
    }

    rlp_log_event(RLP_LOG_INFO, "upd", "Moving launcher home (ota_1 -> ota_0, %lu B, attempt %lu/%u)",
                  (unsigned long)img_len, (unsigned long)attempts, (unsigned)RLP_BKP_MAX_ATTEMPTS);
    if (cb) cb(0, "Copying launcher...");

    uint8_t last_pct = 0;
    for (uint32_t off = 0; off < img_len; off += RLP_MOVE_HOME_CHUNK_SIZE) {
        uint32_t chunk = img_len - off;
        if (chunk > RLP_MOVE_HOME_CHUNK_SIZE) chunk = RLP_MOVE_HOME_CHUNK_SIZE;
        err = esp_partition_read(running, off, buf, chunk);
        if (err == ESP_OK && off % RLP_MOVE_HOME_ERASE_SIZE == 0U) {
            const uint32_t left = (img_len - off + RLP_MOVE_HOME_CHUNK_SIZE - 1U) & ~(RLP_MOVE_HOME_CHUNK_SIZE - 1U);
            err = esp_partition_erase_range(p_ota0, off, left < RLP_MOVE_HOME_ERASE_SIZE ? left : RLP_MOVE_HOME_ERASE_SIZE);
        }
        if (err == ESP_OK) err = esp_partition_write(p_ota0, off, buf, chunk);
        vTaskDelay(1);
        if (err != ESP_OK) {
            rlp_log_event(RLP_LOG_ERR, "upd", "Move home write error @0x%lx: %s",
                          (unsigned long)off, esp_err_to_name(err));
            free(buf);
            rlp_update_release_op(RLP_FLASH_OP_MOVE_HOME);
            return err;
        }
        uint8_t pct = (uint8_t)(((uint64_t)(off + chunk) * 70ULL) / img_len);
        if (cb && pct != last_pct) {
            last_pct = pct;
            cb(pct, "Copying launcher...");
        }
    }

    uint8_t sha_src[32] = {0};
    uint8_t sha_dst[32] = {0};
    err = hash_partition_range(running, img_len, buf, RLP_MOVE_HOME_CHUNK_SIZE,
                               sha_src, cb, 70, 12, "Checking source...");
    if (err == ESP_OK) {
        err = hash_partition_range(p_ota0, img_len, buf, RLP_MOVE_HOME_CHUNK_SIZE,
                                   sha_dst, cb, 82, 13, "Checking home slot...");
    }
    free(buf);
    buf = NULL;

    if (err != ESP_OK || memcmp(sha_src, sha_dst, sizeof(sha_src)) != 0) {
        rlp_log_event(RLP_LOG_ERR, "upd", "Move home SHA-256 mismatch (keeping ota_1)");
        rlp_update_release_op(RLP_FLASH_OP_MOVE_HOME);
        return (err != ESP_OK) ? err : ESP_ERR_IMAGE_INVALID;
    }

    uint32_t dst_len = 0;
    if (!verify_partition_image(p_ota0, &dst_len) || dst_len != img_len) {
        rlp_log_event(RLP_LOG_ERR, "upd", "Move home image verify failed (keeping ota_1)");
        rlp_update_release_op(RLP_FLASH_OP_MOVE_HOME);
        return ESP_ERR_IMAGE_INVALID;
    }

    /* otadata stays on valid ota_1 until this call succeeds. */
    err = esp_ota_set_boot_partition(p_ota0);
    if (err != ESP_OK) {
        rlp_log_event(RLP_LOG_ERR, "upd", "Move home set_boot_partition failed: %s",
                      esp_err_to_name(err));
        rlp_update_release_op(RLP_FLASH_OP_MOVE_HOME);
        return err;
    }

    /* The attempt count stays until ota_0 passes its health check: this ends a move/rollback loop. */
    s_status.move_home_needed = false;
    rlp_sec_clear_last_app_name();
    if (cb) cb(100, "Restarting...");
    rlp_log_event(RLP_LOG_INFO, "upd", "Move home complete; rebooting into ota_0");
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
    return ESP_OK;
}

esp_err_t rlp_update_retry_move_home(void) {
    const esp_app_desc_t *desc = esp_app_get_description();
    if (!s_status.home_layout || !s_status.running_in_ota1 || s_status.pending_verify || !desc) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_staging || !rlp_update_claim_op(RLP_FLASH_OP_SWITCH)) return ESP_ERR_INVALID_STATE;
    esp_err_t err = save_move_home_attempts(desc->app_elf_sha256, 0U);
    if (err != ESP_OK) {
        rlp_update_release_op(RLP_FLASH_OP_SWITCH);
        return err;
    }
    rlp_log_event(RLP_LOG_INFO, "upd", "Restarting to finish the update");
    esp_restart();
    return ESP_OK;
}

/* A new selection counts as "on trial": apps that do not know this would be thrown out at their
 * first normal restart. With the crash guard they need no trial. A failure here changes nothing. */
static void end_app_trial(void) {
    const esp_partition_t *od = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
    esp_ota_select_entry_t e[2];
    if (!od || esp_partition_read(od, 0, &e[0], sizeof(e[0])) != ESP_OK ||
        esp_partition_read(od, SPI_FLASH_SEC_SIZE, &e[1], sizeof(e[1])) != ESP_OK) {
        return;
    }
    const int i = bootloader_common_get_active_otadata(e);
    if (i < 0 || e[i].ota_state != ESP_OTA_IMG_NEW) return;
    e[i].ota_state = ESP_OTA_IMG_VALID; /* The checksum covers only the sequence number */
    if (esp_partition_erase_range(od, (size_t)i * SPI_FLASH_SEC_SIZE, SPI_FLASH_SEC_SIZE) == ESP_OK) {
        esp_partition_write(od, (size_t)i * SPI_FLASH_SEC_SIZE, &e[i], sizeof(e[i]));
    }
}

/* Starts the loader, which puts the large app in the place of the launcher. */
static esp_err_t start_wide_app(void) {
    esp_partition_t *slot = (esp_partition_t *)rlp_space_region();
    esp_err_t err = rlp_wide_prepare_start();
    if (err != ESP_OK) {
        rlp_log_event(RLP_LOG_WARN, "upd", "Large app not ready: %s", esp_err_to_name(err));
        return err;
    }
    /* In the table, ota_1 is the loader. The launcher sees it as the whole app space. */
    slot->address = RLP_WIDE_LOADER;
    slot->size = LDR_PART_SIZE;
    err = esp_ota_set_boot_partition(slot);
    slot->address = RLP_SPACE_OFFSET;
    slot->size = RLP_SPACE_SIZE;
    if (err != ESP_OK) return err;
    end_app_trial();
    rlp_log_event(RLP_LOG_WARN, "upd", "Restarting into the loader for %s", s_status.alt_name);
    rlp_lcd_keep_light();
    if (!rlp_pref_get(RLP_PREF_APP_LED)) rlp_hw_hold_rgb_off();
    REG_WRITE(RLP_APP_NOTE_REG, LDR_NOTE_GO_APP);
    rlp_vault_restart();
    return ESP_OK;
}

static esp_err_t switch_to_other_slot_and_reboot(const char *reason) {
    if (s_staging || !rlp_update_claim_op(RLP_FLASH_OP_SWITCH)) {
        rlp_log_event(RLP_LOG_WARN, "upd", "Refused slot switch (%s): operation active", reason);
        return ESP_ERR_INVALID_STATE;
    }
    if (rlp_wide_app(NULL)) {
        esp_err_t we = start_wide_app();
        if (we == ESP_OK) return we; /* The restart follows */
        rlp_update_release_op(RLP_FLASH_OP_SWITCH);
        return we;
    }
    const esp_partition_t *alt = esp_ota_get_next_update_partition(NULL);
    if (!alt || !verify_partition_image(alt, NULL)) {
        rlp_log_event(RLP_LOG_WARN, "upd", "No valid alternate OTA image for %s", reason);
        rlp_update_release_op(RLP_FLASH_OP_SWITCH);
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = esp_ota_set_boot_partition(alt);
    if (err == ESP_OK) {
        rlp_log_event(RLP_LOG_WARN, "upd", "Switching boot slot to %s (%s) and rebooting",
                      alt->label, reason);
        if (!rlp_update_is_launcher_name(s_status.alt_name)) {
            if (s_status.crash_guard) end_app_trial();
            rlp_lcd_keep_light();
            if (!rlp_pref_get(RLP_PREF_APP_LED)) rlp_hw_hold_rgb_off();
        }
        rlp_vault_restart();
        return ESP_OK;
    }
    rlp_update_release_op(RLP_FLASH_OP_SWITCH);
    return err;
}

esp_err_t rlp_update_rollback_and_reboot(void) {
    if (s_status.pending_verify) {
        rlp_txn_mark_rolled_back("Failed health check / user rollback");
        rlp_log_event(RLP_LOG_WARN, "upd", "Triggering ESP-IDF automatic rollback!");
        return esp_ota_mark_app_invalid_rollback_and_reboot();
    }
    /* Rollback means an older launcher. Another app is started only from the LCD. */
    if (!s_status.alt_img_valid || !rlp_update_is_launcher_name(s_status.alt_name)) {
        rlp_log_event(RLP_LOG_WARN, "upd", "No previous launcher in the other slot");
        return ESP_ERR_NOT_FOUND;
    }
    const esp_err_t ve = rlp_vault_check_launcher(esp_ota_get_next_update_partition(NULL), s_status.alt_used_bytes);
    if (ve != ESP_OK) return ve;
    return switch_to_other_slot_and_reboot("rollback");
}

esp_err_t rlp_update_start_other_slot(void) {
    if (rlp_destruct_is_locked()) {
        rlp_log_event(RLP_LOG_WARN, "upd", "Refused start: board is locked");
        return ESP_ERR_NOT_ALLOWED;
    }
    if (s_status.home_layout && s_status.running_in_ota1) {
        rlp_log_event(RLP_LOG_WARN, "upd", "Refused start: Update not finished");
        return ESP_ERR_INVALID_STATE;
    }
    /* Arduino apps mark themselves valid, so older bootloaders would never return to the launcher. */
    if (s_status.alt_img_valid &&
        !rlp_update_is_launcher_name(s_status.alt_name) &&
        !s_status.return_supported) {
        rlp_log_event(RLP_LOG_WARN, "upd", "Refused start: Needs USB bootloader update");
        return ESP_ERR_NOT_SUPPORTED;
    }
    return switch_to_other_slot_and_reboot("start");
}

esp_err_t rlp_update_stage_begin(uint32_t expected_size) {
    if (s_staging) return ESP_ERR_INVALID_STATE;
    if (s_status.home_layout && s_status.running_in_ota1) {
        rlp_log_event(RLP_LOG_WARN, "upd", "Refused staging: Update not finished");
        return ESP_ERR_INVALID_STATE;
    }
    const esp_partition_t *alt = get_alt_stage_part();
    if (!alt) return ESP_ERR_NOT_FOUND;
    if (expected_size > 0 && expected_size > alt->size) return ESP_ERR_INVALID_SIZE;
    /* A large app goes with its layout: the new image needs the space of the loader too. */
    rlp_space_plan_t plan;
    rlp_space_current(&plan);
    esp_err_t err = plan.wide ? rlp_space_reset() : ESP_OK;
    if (err == ESP_OK) err = set_stage_dirty(alt->address);
    if (err != ESP_OK) return err;
    err = esp_ota_begin(alt, expected_size > 0 ? expected_size : OTA_WITH_SEQUENTIAL_WRITES, &s_stage_handle);
    if (err == ESP_OK) {
        s_stage_part = alt;
        s_staging = true;
        rlp_log_event(RLP_LOG_INFO, "upd", "Staging update into inactive slot %s", alt->label);
    } else {
        rlp_update_invalidate_alt_slot();
    }
    return err;
}

esp_err_t rlp_update_stage_write(const void *data, uint32_t len) {
    if (!s_staging || !data || len == 0) return ESP_ERR_INVALID_STATE;
    return esp_ota_write(s_stage_handle, data, len);
}

esp_err_t rlp_update_stage_read(uint32_t offset, void *buf, uint32_t len) {
    if (!s_staging || !s_stage_part || !buf || len == 0) return ESP_ERR_INVALID_STATE;
    if (offset > s_stage_part->size || len > s_stage_part->size - offset) {
        return ESP_ERR_INVALID_SIZE;
    }
    return esp_partition_read(s_stage_part, offset, buf, len);
}

esp_err_t rlp_update_stage_go_wide(void) {
    if (s_staging) {
        esp_ota_abort(s_stage_handle);
        s_staging = false;
        s_stage_handle = 0;
        s_stage_part = NULL;
        return ESP_OK;
    }
    const esp_partition_t *alt = get_alt_stage_part();
    return alt ? set_stage_dirty(alt->address) : ESP_ERR_NOT_FOUND;
}

esp_err_t rlp_update_stage_finish_wide(void) {
    esp_err_t err = set_stage_dirty(0);
    refresh_alt_slot_status();
    return err;
}

esp_err_t rlp_update_stage_finish_no_switch(void) {
    if (!s_staging || !s_stage_part) return ESP_ERR_INVALID_STATE;
    const esp_partition_t *part = s_stage_part;
    esp_err_t err = esp_ota_end(s_stage_handle);
    s_staging = false;
    s_stage_handle = 0;
    s_stage_part = NULL;
    if (err != ESP_OK) {
        rlp_log_event(RLP_LOG_ERR, "upd", "esp_ota_end validation failed: %s", esp_err_to_name(err));
        return err;
    }
    if (!verify_partition_image(part, NULL)) {
        rlp_log_event(RLP_LOG_ERR, "upd", "Post-write image verification failed");
        return ESP_ERR_IMAGE_INVALID;
    }
    err = set_stage_dirty(0);
    refresh_alt_slot_status();
    return err;
}

esp_err_t rlp_update_invalidate_alt_slot(void) {
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *alt = rlp_space_supported()
        ? rlp_space_region()
        : esp_ota_get_next_update_partition(NULL);
    if (!alt || alt == running || alt->size < 4096U) {
        return ESP_ERR_NOT_FOUND;
    }
    if (s_status.home_layout && s_status.running_in_ota1 && s_status.pending_verify) {
        rlp_log_event(RLP_LOG_WARN, "upd", "Refused erasing %s while PENDING_VERIFY", alt->label);
        return ESP_ERR_INVALID_STATE;
    }
    if (rlp_wide_app(NULL)) rlp_wide_forget();
    esp_err_t err = esp_partition_erase_range(alt, 0, 4096U);
    if (err == ESP_OK) {
        set_stage_dirty(0);
        rlp_sec_clear_last_app_name();
    }
    refresh_alt_slot_status();
    return err;
}

esp_err_t rlp_update_stage_commit(const rlp_fw_meta_t *candidate_meta) {
    if (!s_staging) return ESP_ERR_INVALID_STATE;
    if (candidate_meta) {
        rlp_compat_result_t c = rlp_check_update_eligible(
            &s_meta, candidate_meta, RLP_HW_COMPAT_ID, RLP_BOOTLOADER_MAJOR);
        if (c != RLP_COMPAT_OK) {
            rlp_update_stage_abort();
            rlp_log_event(RLP_LOG_ERR, "upd", "Rejected candidate update: %s", rlp_compat_str(c));
            return ESP_ERR_INVALID_VERSION;
        }
    }
    esp_err_t err = esp_ota_end(s_stage_handle);
    s_staging = false;
    s_stage_handle = 0;
    if (err != ESP_OK) {
        rlp_log_event(RLP_LOG_ERR, "upd", "esp_ota_end validation failed: %s", esp_err_to_name(err));
        rlp_update_invalidate_alt_slot();
        return err;
    }
    if (!verify_partition_image(s_stage_part, NULL)) {
        rlp_log_event(RLP_LOG_ERR, "upd", "Post-write image verification failed");
        rlp_update_invalidate_alt_slot();
        return ESP_ERR_IMAGE_INVALID;
    }
    if (candidate_meta) {
        /* manifest.json is not signed; the version inside the signed image is authoritative.
         * Without this check an old signed binary could be replayed under a newer manifest. */
        esp_app_desc_t desc = {0};
        const char *want = candidate_meta->version;
        if (*want == 'v' || *want == 'V') want++;
        if (esp_ota_get_partition_description(s_stage_part, &desc) != ESP_OK ||
            strncmp(desc.version, want, sizeof(desc.version)) != 0) {
            rlp_log_event(RLP_LOG_ERR, "upd", "Image version %.31s != manifest %.31s", desc.version, want);
            rlp_update_invalidate_alt_slot();
            return ESP_ERR_INVALID_VERSION;
        }
    }
    err = rlp_vault_check_launcher(s_stage_part, 0);
    if (err != ESP_OK) {
        rlp_update_invalidate_alt_slot();
        return err == ESP_ERR_INVALID_VERSION ? ESP_ERR_NOT_ALLOWED : err;
    }
    err = set_stage_dirty(0);
    if (err != ESP_OK) return err;
    rlp_sec_clear_last_app_name();
    const esp_partition_t *boot_part = esp_ota_get_next_update_partition(NULL);
    return esp_ota_set_boot_partition(boot_part ? boot_part : s_stage_part);
}

void rlp_update_stage_abort(void) {
    if (s_staging) {
        esp_ota_abort(s_stage_handle);
        s_staging = false;
        s_stage_handle = 0;
        s_stage_part = NULL;
        rlp_update_invalidate_alt_slot();
    }
}

/* Two marks in the sector for radio calibration data, which nothing in this layout uses. The
 * bootloader reads the first one (launcher_return.c). Each is followed by its inverse. An app that
 * erases the sector only brings back the defaults. */
#define MARK_PART_OFF 0xD000U
#define MARK_STAY     0x59415453U /* "STAY" */
#define MARK_WIPE     0x45504957U /* "WIPE" */
#define MARK_DECOY    0x59434544U /* "DECY" */
#define MARK_WIPE_CARD  0x43504957U /* "WIPC" */
#define MARK_DECOY_CARD 0x43434544U /* "DECC" */
#define MARK_OFF      0x30U       /* Added to each: the launcher goes too */

static const uint32_t k_wipe_marks[] = { /* By rlp_wipe_mark_t */
    0U, MARK_WIPE, MARK_DECOY, MARK_WIPE_CARD, MARK_DECOY_CARD,
    MARK_WIPE + MARK_OFF, MARK_DECOY + MARK_OFF, MARK_WIPE_CARD + MARK_OFF, MARK_DECOY_CARD + MARK_OFF,
};

static bool read_marks(uint32_t m[4]) {
    return esp_flash_read(NULL, m, MARK_PART_OFF, 16U) == ESP_OK;
}

static uint32_t mark_at(const uint32_t m[4], int i) {
    return m[i] == ~m[i + 1] ? m[i] : 0U;
}

static esp_err_t write_marks(uint32_t stay, uint32_t wipe) {
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_PHY, NULL);
    if (!p || p->address != MARK_PART_OFF) return ESP_ERR_NOT_SUPPORTED;
    uint32_t m[4] = { UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX };
    if (stay) { m[0] = stay; m[1] = ~stay; }
    if (wipe) { m[2] = wipe; m[3] = ~wipe; }
    uint32_t old[4];
    if (read_marks(old) && memcmp(old, m, sizeof(m)) == 0) return ESP_OK;
    esp_err_t err = esp_partition_erase_range(p, 0, p->size);
    if (err == ESP_OK) err = esp_partition_write(p, 0, m, sizeof(m));
    return err;
}

bool rlp_update_reset_mode_supported(void) {
    return s_status.reset_mode_ok;
}

rlp_reset_mode_t rlp_update_get_reset_mode(void) {
    uint32_t m[4];
    return read_marks(m) && mark_at(m, 0) == MARK_STAY ? RLP_RESET_STAY : RLP_RESET_HOME;
}

esp_err_t rlp_update_set_reset_mode(rlp_reset_mode_t mode) {
    if (!rlp_update_reset_mode_supported()) return ESP_ERR_NOT_SUPPORTED;
    uint32_t m[4];
    if (!read_marks(m)) return ESP_FAIL;
    return write_marks(mode == RLP_RESET_STAY ? MARK_STAY : 0U, mark_at(m, 2));
}

rlp_wipe_mark_t rlp_update_get_wipe_mark(void) {
    uint32_t m[4];
    if (!read_marks(m)) return RLP_WIPE_MARK_NONE;
    const uint32_t w = mark_at(m, 2);
    for (int i = RLP_WIPE_MARK_FIRST; i <= RLP_WIPE_MARK_LAST; ++i) {
        if (w == k_wipe_marks[i]) return (rlp_wipe_mark_t)i;
    }
    return RLP_WIPE_MARK_NONE;
}

/* The RESET setting goes back to its default with every wipe. */
esp_err_t rlp_update_set_wipe_mark(rlp_wipe_mark_t mark) {
    return write_marks(0U, mark <= RLP_WIPE_MARK_LAST ? k_wipe_marks[mark] : 0U);
}

#if __has_include("rlp_build_id.h")
#include "rlp_build_id.h" /* scripts/build_id.py */
#else
#define RLP_BUILD_COMMIT "unknown"
#endif
const char *rlp_build_commit(void) { return RLP_BUILD_COMMIT; }
