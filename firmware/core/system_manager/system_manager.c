#include "system_manager/system_manager.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "app_manager/app_download.h"
#include "app_manager/app_space.h"
#include "app_manager/app_updates.h"
#include "app_manager/sd_files.h"
#include "app_ui.h"
#include "esp_flash.h"
#include "esp_flash_internal.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_spiffs.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "github_manager/github_manager.h"
#include "logging_manager/logging_manager.h"
#include "network_manager/network_manager.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "rlp_version.h"
#include "storage/sd_driver.h"
#include "storage_manager/launcher_backup.h"
#include "storage_manager/storage_manager.h"
#include "update_manager/update_manager.h"
#include "web_ui/web_server.h"

#define RLP_SYS_NVS_NS   "rlp_sys"
#define RLP_SYS_KEY_STAT "bstate"
#define RLP_BOOT_MAGIC   0x524C4254U /* "RLBT" */

typedef struct {
    uint32_t magic;
    uint32_t boot_count;
    uint32_t consecutive_fails;
    int32_t  last_reset_reason;
    uint8_t  last_boot_result;
    uint8_t  safe_mode_req;
    char     current_slot[17];
    char     prev_slot[17];
    char     prev_good_version[32];
    char     recovery_reason[64];
} rlp_boot_persist_t;

static rlp_sys_state_t  s_state = RLP_SYS_BOOTING;
static rlp_boot_state_t s_bs;

static void save_persist(void) {
    rlp_boot_persist_t p;
    memset(&p, 0, sizeof(p));
    p.magic = RLP_BOOT_MAGIC;
    p.boot_count = s_bs.boot_count;
    p.consecutive_fails = s_bs.consecutive_fails;
    p.last_reset_reason = s_bs.last_reset_reason;
    p.last_boot_result = s_bs.last_boot_result;
    p.safe_mode_req = s_bs.safe_mode_requested ? 1 : 0;
    snprintf(p.current_slot, sizeof(p.current_slot), "%s", s_bs.current_slot);
    snprintf(p.prev_slot, sizeof(p.prev_slot), "%s", s_bs.prev_slot);
    snprintf(p.prev_good_version, sizeof(p.prev_good_version), "%s", s_bs.prev_good_version);
    snprintf(p.recovery_reason, sizeof(p.recovery_reason), "%s", s_bs.recovery_reason);

    nvs_handle_t h = 0;
    if (nvs_open(RLP_SYS_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, RLP_SYS_KEY_STAT, &p, sizeof(p));
        nvs_commit(h);
        nvs_close(h);
    }
}

bool rlp_sys_is_crash_reset(int reset_reason) {
    switch ((esp_reset_reason_t)reset_reason) {
        case ESP_RST_PANIC:
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT:
            return true;
        default:
            /* POWERON, SW (intentional restart), EXT, DEEPSLEEP, BROWNOUT are NOT crash loops */
            return false;
    }
}

void rlp_sys_set_state(rlp_sys_state_t state) {
    s_state = state;
    rlp_log_event(RLP_LOG_INFO, "sys", "State -> %s", rlp_sys_state_str(state));
}

rlp_sys_state_t rlp_sys_get_state(void) { return s_state; }

const char *rlp_sys_state_str(rlp_sys_state_t state) {
    switch (state) {
        case RLP_SYS_BOOTING:     return "BOOTING";
        case RLP_SYS_VALIDATING:  return "VALIDATING";
        case RLP_SYS_HW_INIT:     return "HW_INIT";
        case RLP_SYS_DIAGNOSTICS: return "DIAGNOSTICS";
        case RLP_SYS_CONFIG_LOAD: return "CONFIG_LOAD";
        case RLP_SYS_APP_INIT:    return "APP_INIT";
        case RLP_SYS_RUNNING:     return "RUNNING";
        case RLP_SYS_SAFE_MODE:   return "SAFE_MODE";
        case RLP_SYS_RECOVERY:    return "RECOVERY";
        case RLP_SYS_FAULT:       return "FAULT";
        default:                  return "UNKNOWN";
    }
}

const char *rlp_sys_boot_result_str(uint8_t res) {
    switch ((rlp_boot_result_t)res) {
        case RLP_BOOT_RES_OK:          return "OK";
        case RLP_BOOT_RES_HEALTH_FAIL: return "HEALTH_FAIL";
        case RLP_BOOT_RES_CRASH_RESET: return "CRASH_RESET";
        case RLP_BOOT_RES_SAFE_MODE:   return "SAFE_MODE";
        case RLP_BOOT_RES_RECOVERY:    return "RECOVERY";
        default:                       return "UNKNOWN";
    }
}

void rlp_sys_boot_state_load(int reset_reason, const char *cur_slot, bool pending_verify) {
    memset(&s_bs, 0, sizeof(s_bs));
    rlp_boot_persist_t p;
    memset(&p, 0, sizeof(p));

    nvs_handle_t h = 0;
    if (nvs_open(RLP_SYS_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t sz = sizeof(p);
        if (nvs_get_blob(h, RLP_SYS_KEY_STAT, &p, &sz) == ESP_OK && p.magic == RLP_BOOT_MAGIC) {
            s_bs.boot_count = p.boot_count;
            s_bs.consecutive_fails = p.consecutive_fails;
            s_bs.last_boot_result = p.last_boot_result;
            s_bs.safe_mode_requested = (p.safe_mode_req != 0);
            snprintf(s_bs.prev_slot, sizeof(s_bs.prev_slot), "%s", p.current_slot);
            snprintf(s_bs.prev_good_version, sizeof(s_bs.prev_good_version), "%s", p.prev_good_version);
            snprintf(s_bs.recovery_reason, sizeof(s_bs.recovery_reason), "%s", p.recovery_reason);
        }
        nvs_close(h);
    }

    s_bs.boot_count++;
    s_bs.last_reset_reason = reset_reason;
    s_bs.pending_verify = pending_verify;
    snprintf(s_bs.current_slot, sizeof(s_bs.current_slot), "%s", cur_slot ? cur_slot : "unknown");

    bool is_crash = rlp_sys_is_crash_reset(reset_reason);
    rlp_boot_apply_load_outcome(&s_bs.consecutive_fails,
                                &s_bs.last_boot_result,
                                s_bs.recovery_reason,
                                sizeof(s_bs.recovery_reason),
                                is_crash,
                                pending_verify);
    save_persist();
    rlp_log_event(is_crash ? RLP_LOG_WARN : RLP_LOG_INFO, "sys",
                  "Boot #%lu slot=%s prev=%s good=%s fails=%lu",
                  (unsigned long)s_bs.boot_count, s_bs.current_slot,
                  s_bs.prev_slot[0] ? s_bs.prev_slot : "-",
                  s_bs.prev_good_version[0] ? s_bs.prev_good_version : "-",
                  (unsigned long)s_bs.consecutive_fails);
}

const rlp_boot_state_t *rlp_sys_boot_state_get(void) { return &s_bs; }

void rlp_sys_boot_record_healthy(const char *fw_version) {
    s_bs.consecutive_fails = 0;
    s_bs.pending_verify = false;
    s_bs.safe_mode_requested = false;
    s_bs.last_boot_result = RLP_BOOT_RES_OK;
    s_bs.recovery_reason[0] = '\0';
    if (fw_version && fw_version[0]) {
        snprintf(s_bs.prev_good_version, sizeof(s_bs.prev_good_version), "%s", fw_version);
    }
    save_persist();
}

void rlp_sys_boot_record_failure(const char *reason, uint8_t result_code) {
    s_bs.consecutive_fails++;
    s_bs.last_boot_result = result_code;
    snprintf(s_bs.recovery_reason, sizeof(s_bs.recovery_reason), "%s", reason ? reason : "Boot failure");
    save_persist();
}

void rlp_sys_request_safe_mode(const char *reason) {
    s_bs.safe_mode_requested = true;
    s_bs.last_boot_result = RLP_BOOT_RES_SAFE_MODE;
    snprintf(s_bs.recovery_reason, sizeof(s_bs.recovery_reason), "%s", reason ? reason : "User safe mode");
    save_persist();
    rlp_log_event(RLP_LOG_WARN, "sys", "Safe Mode queued for next reboot: %s", s_bs.recovery_reason);
    esp_restart();
}

uint32_t rlp_sys_boot_fail_count_inc(void) {
    return s_bs.consecutive_fails;
}

void rlp_sys_boot_fail_count_clear(void) {
    s_bs.consecutive_fails = 0;
    save_persist();
}

uint32_t rlp_sys_boot_fail_count_get(void) {
    return s_bs.consecutive_fails;
}

bool rlp_sys_should_enter_recovery(bool force_btn_held, bool diag_recovery_required) {
    return rlp_boot_should_enter_recovery(force_btn_held, diag_recovery_required, s_bs.consecutive_fails);
}

bool rlp_sys_should_enter_safe_mode(void) {
    return rlp_boot_should_enter_safe_mode(s_bs.safe_mode_requested, s_bs.consecutive_fails);
}

void rlp_sys_safe_restart(const char *reason) {
    rlp_log_event(RLP_LOG_WARN, "sys", "Safe restart requested: %s", reason ? reason : "user");
    s_bs.consecutive_fails = 0;
    s_bs.safe_mode_requested = false;
    s_bs.last_boot_result = RLP_BOOT_RES_OK;
    save_persist();
    esp_restart();
}

static void feed_wdt_if_subscribed(void) {
    if (esp_task_wdt_status(NULL) == ESP_OK) {
        esp_task_wdt_reset();
    }
    vTaskDelay(1);
}

static bool verify_erased_region(const esp_partition_t *p, size_t offset, size_t len) {
    uint8_t buf[256];
    if (len > sizeof(buf)) len = sizeof(buf);
    if (esp_partition_read(p, offset, buf, len) != ESP_OK) return false;
    for (size_t i = 0; i < len; ++i) {
        if (buf[i] != 0xFFU) return false;
    }
    return true;
}

static esp_err_t erase_and_verify_part(esp_partition_type_t type,
                                       esp_partition_subtype_t subtype,
                                       const char *label) {
    const esp_partition_t *p = esp_partition_find_first(type, subtype, label);
    if (!p) {
        rlp_log_event(RLP_LOG_ERR, "wipe", "Partition not found: %s", label ? label : "?");
        return ESP_ERR_NOT_FOUND;
    }

    const size_t chunk = 0x10000U; /* 64 KB chunks keep TWDT responsive */
    for (size_t off = 0; off < p->size; off += chunk) {
        size_t len = (p->size - off < chunk) ? (p->size - off) : chunk;
        esp_err_t err = esp_partition_erase_range(p, off, len);
        if (err != ESP_OK) {
            rlp_log_event(RLP_LOG_ERR, "wipe", "Erase failed on %s @0x%x: %s",
                          p->label, (unsigned)off, esp_err_to_name(err));
            return err;
        }
        feed_wdt_if_subscribed();
    }

    /* Check start, middle, and end for 0xFF */
    size_t sample = (p->size < 256U) ? p->size : 256U;
    size_t mid = (p->size / 2U) & ~(size_t)0xFFU;
    if (mid + sample > p->size) mid = 0;
    size_t end = p->size - sample;

    if (!verify_erased_region(p, 0, sample) ||
        !verify_erased_region(p, mid, sample) ||
        !verify_erased_region(p, end, sample)) {
        rlp_log_event(RLP_LOG_ERR, "wipe", "Verify failed on %s", p->label);
        return ESP_FAIL;
    }
    rlp_log_event(RLP_LOG_INFO, "wipe", "Erased and verified %s (%u B)",
                  p->label, (unsigned)p->size);
    return ESP_OK;
}

#define SHRED_BUF   4096U
#define SHRED_SMALL 65536 /* Saved settings and lists. Apps are larger and hold nothing personal */

/* Deleting a file on a card leaves its content there, so it is overwritten first. The card may keep
 * an old copy in spare blocks that nobody can reach from here. */
static bool s_shred_missed;

static bool overwrite_file(const char *path, bool small_only) {
    struct stat st;
    if (stat(path, &st) != 0) return false;
    if (st.st_size <= 0 || (small_only && st.st_size > SHRED_SMALL)) return true;
    uint8_t *zero = calloc(1, SHRED_BUF);
    if (!zero) return false;
    const int fd = open(path, O_WRONLY);
    bool ok = fd >= 0;
    for (long left = (long)st.st_size; ok && left > 0;) {
        const size_t n = left < (long)SHRED_BUF ? (size_t)left : SHRED_BUF;
        ok = write(fd, zero, n) == (ssize_t)n;
        left -= (long)n;
        feed_wdt_if_subscribed();
    }
    if (fd >= 0) {
        if (fsync(fd) != 0) ok = false;
        close(fd);
    }
    free(zero);
    return ok;
}

bool rlp_sys_shred_file(const char *path) {
    return overwrite_file(path, false) && unlink(path) == 0;
}

/* Files of OverSeer on the card. The names in a folder are read anew after each delete.
 * Whatever cannot be deleted stays at the front of the folder and is skipped: the rest still goes. */
static bool delete_tree(char *path, size_t cap, int depth, bool small_only) {
    DIR *d = depth < 8 ? opendir(path) : NULL;
    if (!d) return false;
    const size_t len = strlen(path);
    uint32_t kept = 0;
    uint32_t at = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (at++ < kept) continue;
        bool ok;
        if ((size_t)snprintf(path + len, cap - len, "/%s", e->d_name) >= cap - len) ok = false;
        else if (e->d_type == DT_DIR) ok = delete_tree(path, cap, depth + 1, small_only);
        else {
            const bool gone = overwrite_file(path, small_only);
            ok = unlink(path) == 0 && gone;
            if (!ok && access(path, F_OK) != 0) { /* Deleted, but its content is still on the card */
                ok = true;
                s_shred_missed = true;
            }
        }
        path[len] = '\0';
        feed_wdt_if_subscribed();
        if (!ok) {
            kept++;
            continue;
        }
        rewinddir(d);
        at = 0;
    }
    closedir(d);
    return kept == 0U && rmdir(path) == 0;
}

/* All folders that OverSeer makes, with everything in them. */
static bool erase_card(void) {
    static const char *const dirs[] = { "/sdcard/overseer", "/sdcard/firmware", "/sdcard/launcher" };
    bool ok = true;
    s_shred_missed = false;
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
        char path[300];
        struct stat st;
        snprintf(path, sizeof(path), "%s", dirs[i]);
        if (stat(path, &st) == 0 && !delete_tree(path, sizeof(path), 0, i > 0U)) ok = false;
    }
    return ok && !s_shred_missed;
}

/* A file that another task has open cannot be deleted, and it could write a new one afterwards. */
static void stop_card_jobs(void) {
    rlp_fm_cancel();
    rlp_launcher_bkp_cancel();
    for (int i = 0; i < 120; ++i) {
        rlp_fm_status_t fm;
        rlp_fm_get_status(&fm);
        if (!fm.busy && !rlp_upd_busy() && !rlp_launcher_bkp_is_busy()) break;
        feed_wdt_if_subscribed();
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/* The card is checked afterwards, and a card that failed gets a second try. */
static esp_err_t format_card(void) {
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < 2; ++i) {
        err = rlp_sd_erase_all("/sdcard", feed_wdt_if_subscribed);
        if (err == ESP_ERR_TIMEOUT) break; /* No card */
        const bool made = err == ESP_OK || err == ESP_ERR_INVALID_RESPONSE;
        const bool good = made && rlp_sd_empty_and_good("/sdcard");
        rlp_log_event(good && err == ESP_OK ? RLP_LOG_INFO : RLP_LOG_ERR, "wipe", "Whole SD card: %s%s", esp_err_to_name(err),
                      made && !good ? ", but it does not work" : "");
        if (good && err == ESP_OK) break;
        if (made && !good) err = ESP_FAIL;
        rlp_sd_unmount();
        feed_wdt_if_subscribed();
    }
    return err;
}

esp_err_t rlp_sys_format_card(void) {
    if (!rlp_update_claim_op(RLP_FLASH_OP_WIPE)) return ESP_ERR_INVALID_STATE;
    rlp_log_event(RLP_LOG_WARN, "wipe", "Formatting the SD card");
    rlp_web_stop();
    rlp_dl_cancel_all();
    rlp_net_stop();
    rlp_app_ui_show_wiping("Erasing the SD card. This can take a minute. Do not remove it.");
    stop_card_jobs();
    const esp_err_t err = format_card();
    if (err == ESP_OK) rlp_sys_safe_restart("card formatted");
    rlp_app_ui_show_wipe_error(err == ESP_ERR_TIMEOUT ? "No SD card found."
                               : err == ESP_ERR_INVALID_RESPONSE
                                   ? "The card is empty and works. But it could not erase its old content: special programs can still find it."
                                   : "The card could not be formatted. Try it on a PC, or use another card.");
    rlp_update_release_op(RLP_FLASH_OP_WIPE);
    return err;
}

/* The boot loader starts nothing without the first sector of an app. Everything else on the chip stays
 * usable: the launcher can be flashed again over USB. The caller must restart at once. */
static esp_err_t disable_launcher(void) {
    esp_err_t err = esp_flash_set_dangerous_write_protection(esp_flash_default_chip, false);
    static const esp_partition_subtype_t slots[] = { ESP_PARTITION_SUBTYPE_APP_OTA_1, ESP_PARTITION_SUBTYPE_APP_OTA_0 };
    for (size_t i = 0; err == ESP_OK && i < sizeof(slots) / sizeof(slots[0]); ++i) {
        const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, slots[i], NULL);
        if (p) err = esp_flash_erase_region(esp_flash_default_chip, p->address, 4096U);
    }
    return err;
}

/* choices: RLP_WIPE_*, only used with_sd */
static esp_err_t wipe(bool with_sd, unsigned choices) {
    const bool decoy = (choices & RLP_WIPE_DECOY) != 0U;
    const bool whole_card = (choices & RLP_WIPE_CARD) != 0U;
    if (!rlp_update_claim_op(RLP_FLASH_OP_WIPE)) {
        rlp_log_event(RLP_LOG_WARN, "wipe", "Refused wipe while flash operation is running");
        return ESP_ERR_INVALID_STATE;
    }
    rlp_gh_status_t gs;
    rlp_gh_get_status(&gs);
    if (gs.downloading) {
        rlp_log_event(RLP_LOG_WARN, "wipe", "Refused wipe while firmware download is running");
        rlp_update_release_op(RLP_FLASH_OP_WIPE);
        return ESP_ERR_INVALID_STATE;
    }

    rlp_log_event(RLP_LOG_WARN, "wipe", "Starting device wipe (settings, files, app and its data; SD %s)",
                  whole_card ? "all" : with_sd ? "files too" : "kept");
    rlp_web_stop();
    rlp_web_sign_out();
    rlp_dl_cancel_all();
    rlp_net_stop();
    rlp_log_enable_file(false);

    /* From here on the wipe also goes on after a power loss. */
    if (with_sd) rlp_update_set_wipe_mark(RLP_WIPE_MARK(choices));
    if (decoy) rlp_app_ui_show_move_home(12, "Installing update...");
    else rlp_app_ui_show_wiping(whole_card ? "Erasing everything, also the whole SD card."
                                : with_sd ? "Erasing settings, files, the app and its data."
                                        : "Erasing settings, files and the app. SD kept.");
    feed_wdt_if_subscribed();

    /* The table goes back to default first, while the stored plan can still be written. */
    bool wipe_app = rlp_space_supported() && esp_ota_get_running_partition() != rlp_space_region();
    bool space_ok = !wipe_app || rlp_space_reset() == ESP_OK;

    /* Unmount filesystems/NVS cleanly before raw partition erase. */
    esp_vfs_spiffs_unregister("seerfs");
    nvs_flash_deinit();

    const struct {
        esp_partition_type_t    type;
        esp_partition_subtype_t subtype;
        const char             *label;
    } targets[] = {
        { ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS,      "nvs" },
        { ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS,   "seerfs" },
    };

    char failed[64] = {0};
    bool any_fail = false;
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); ++i) {
        if (erase_and_verify_part(targets[i].type, targets[i].subtype, targets[i].label) != ESP_OK) {
            any_fail = true;
            size_t cur = strlen(failed);
            snprintf(failed + cur, sizeof(failed) - cur, "%s%s",
                     cur ? ", " : "", targets[i].label);
        }
    }

    if (decoy) rlp_app_ui_show_move_home(38, "Installing update...");
    bool card_ok = true;
    if (with_sd && (rlp_storage_sd_available() || rlp_storage_sd_mount() == ESP_OK)) {
        stop_card_jobs();
        card_ok = erase_card();
    }
    /* Also a card that cannot be read: a power loss may have left it without a file system. */
    if (whole_card) {
        const esp_err_t ce = format_card();
        /* No answer means no card. If one was there before, it is a failure. */
        card_ok = ce == ESP_OK || (ce == ESP_ERR_TIMEOUT && !rlp_storage_sd_available());
    }
    if (!card_ok) {
        any_fail = true;
        size_t cur = strlen(failed);
        snprintf(failed + cur, sizeof(failed) - cur, "%s%s", cur ? ", " : "", whole_card ? "SD card" : "SD files");
    }
    if (decoy) rlp_app_ui_show_move_home(61, "Installing update...");

    if (wipe_app && (!space_ok || erase_and_verify_part(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, "ota_1") != ESP_OK)) {
        any_fail = true;
        size_t cur = strlen(failed);
        snprintf(failed + cur, sizeof(failed) - cur, "%sapp", cur ? ", " : "");
    }

    if (decoy) rlp_app_ui_show_move_home(100, "Installing update...");
    /* One try is enough: a part that cannot be erased would only stop every start. */
    if (with_sd) rlp_update_set_wipe_mark(RLP_WIPE_MARK_NONE);

    /* Also after a failed part. The mark is gone already, or it would erase a newly flashed board again. */
    if ((choices & RLP_WIPE_DISABLE) != 0U) {
        rlp_log_event(RLP_LOG_WARN, "wipe", "Erased%s%s; the launcher goes now", any_fail ? ", but not: " : "", failed);
        vTaskDelay(pdMS_TO_TICKS(100));
        if (disable_launcher() == ESP_OK) esp_restart();
        any_fail = true;
        size_t cur = strlen(failed);
        snprintf(failed + cur, sizeof(failed) - cur, "%slauncher", cur ? ", " : "");
    }

    if (any_fail) {
        char msg[112];
        snprintf(msg, sizeof(msg), "Failed: %s.%s", failed, with_sd ? "" : " SD card was not touched.");
        rlp_log_event(RLP_LOG_ERR, "wipe", "Device wipe incomplete: %s", failed);
        rlp_app_ui_show_wipe_error(decoy ? NULL : msg);
        rlp_update_release_op(RLP_FLASH_OP_WIPE);
        return ESP_FAIL;
    }

    rlp_log_event(RLP_LOG_WARN, "wipe", "Device wipe complete; restarting");
    esp_restart();
    return ESP_OK;
}

esp_err_t rlp_sys_wipe_device(void) {
    return wipe(false, 0U);
}

esp_err_t rlp_sys_self_destruct(bool decoy, bool whole_card, bool disable) {
    return wipe(true, (decoy ? RLP_WIPE_DECOY : 0U) | (whole_card ? RLP_WIPE_CARD : 0U) |
                      (disable ? RLP_WIPE_DISABLE : 0U));
}
