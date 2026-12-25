#include "storage_manager/storage_manager.h"
#include "hardware_manager/board_find.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_flash.h"
#include "esp_partition.h"
#include "esp_spiffs.h"
#include "app_manager/app_space.h"
#include "logging_manager/logging_manager.h"
#include "nvs_flash.h"
#include "storage/sd_driver.h"
#include "storage_manager/settings_file.h"
#include "vault/vault.h"
#include "vault/vault_board.h"

static rlp_storage_info_t s_info;

static esp_err_t mount_files(void) {
    esp_vfs_spiffs_conf_t scfg = {
        .base_path = "/storage",
        .partition_label = "seerfs",
        .max_files = 6,
        .format_if_mount_failed = true,
    };
    return esp_vfs_spiffs_register(&scfg);
}

esp_err_t rlp_storage_move_files(uint32_t address) {
    /* The partition list is a RAM copy made for this start. */
    esp_partition_t *p = (esp_partition_t *)esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                                    ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "seerfs");
    if (!p) return ESP_ERR_NOT_FOUND;
    if (p->address == address) return ESP_OK;
    uint8_t *buf = malloc(2U * 4096U);
    if (!buf) return ESP_ERR_NO_MEM;
    rlp_log_enable_file(false);
    esp_vfs_spiffs_unregister("seerfs");
    esp_err_t err = esp_flash_erase_region(NULL, address, p->size);
    for (uint32_t at = 0; err == ESP_OK && at < p->size; at += 4096U) {
        err = esp_flash_read(NULL, buf, p->address + at, 4096U);
        if (err == ESP_OK) err = esp_flash_write(NULL, buf, address + at, 4096U);
        if (err == ESP_OK) err = esp_flash_read(NULL, buf + 4096U, address + at, 4096U);
        if (err == ESP_OK && memcmp(buf, buf + 4096U, 4096U) != 0) err = ESP_ERR_INVALID_CRC;
    }
    free(buf);
    if (err == ESP_OK) p->address = address;
    s_info.spiffs_ok = mount_files() == ESP_OK;
    rlp_log_enable_file(s_info.spiffs_ok);
    return err;
}

/* Settings of this launcher, as far as that shows without opening them. Another firmware may have left
 * its own there: nobody misses those. */
static bool holds_our_settings(void) {
    static const char *const names[] = { "rlp_cfg", "seer_vault", "seer_dead" };
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, NVS_DEFAULT_PART_NAME);
    uint8_t e[32]; /* An entry of NVS; the name stands at 8 */
    for (uint32_t at = 0; p && at + sizeof(e) <= p->size; at += sizeof(e)) {
        if (esp_partition_read_raw(p, at, e, sizeof(e)) != ESP_OK) return true;
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
            if (e[0] == 0U && memcmp(e + 8, names[i], strlen(names[i]) + 1U) == 0) return true;
        }
    }
    return false;
}

esp_err_t rlp_storage_erase_settings(void) {
    if (!s_info.nvs_damaged) return ESP_ERR_INVALID_STATE;
    rlp_log_event(RLP_LOG_WARN, "stor", "All settings are erased");
    return nvs_flash_erase();
}

esp_err_t rlp_storage_init(void) {
    memset(&s_info, 0, sizeof(s_info));

    rlp_space_claim_nvs();
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        s_info.nvs_damaged = holds_our_settings();
        if (!s_info.nvs_damaged) {
            nvs_flash_erase();
            err = nvs_flash_init();
        }
    }
    s_info.nvs_ok = (err == ESP_OK);
    rlp_log_event(s_info.nvs_ok ? RLP_LOG_INFO : RLP_LOG_ERR, "stor",
                  "NVS: %s", esp_err_to_name(err));
    s_info.restore_cut = s_info.nvs_ok && rlp_sf_clean_cut();
    if (s_info.nvs_ok) rlp_vault_boot();
    if (s_info.restore_cut) {
        rlp_vault_scrub_later();
        rlp_log_event(RLP_LOG_WARN, "stor", "Restoring all settings was cut off: they are at default now");
    }

    err = mount_files();
    s_info.spiffs_ok = (err == ESP_OK);
    if (s_info.spiffs_ok) {
        rlp_storage_cleanup_temp_files();
        rlp_storage_refresh();
        rlp_log_enable_file(true);
        rlp_log_event(s_info.spiffs_low_warn ? RLP_LOG_WARN : RLP_LOG_INFO, "stor",
                      "SPIFFS OK (%lu/%lu KB, %lu KB free)",
                      (unsigned long)s_info.spiffs_used_kb,
                      (unsigned long)s_info.spiffs_total_kb,
                      (unsigned long)s_info.spiffs_free_kb);
    } else {
        rlp_log_event(RLP_LOG_ERR, "stor", "SPIFFS fail: %s", esp_err_to_name(err));
    }

#if RLP_HEADLESS
    rlp_board_card_pins();
#endif
    err = rlp_storage_sd_mount();
    if (err != ESP_OK) {
        rlp_log_event(RLP_LOG_INFO, "stor", "SD optional: not fitted");
    }

    return (s_info.nvs_ok && s_info.spiffs_ok) ? ESP_OK : ESP_FAIL;
}

bool rlp_storage_sd_available(void) { return s_info.sd_ok; }

/* Then the first names in the list are made of 0xFF only. The file list hides them. */
static bool format_was_cut(void) {
    DIR *d = opendir("/sdcard");
    const struct dirent *e = d ? readdir(d) : NULL;
    const bool cut = e && e->d_name[0] != '\0' && strspn(e->d_name, "\xFF.") == strlen(e->d_name);
    if (d) closedir(d);
    return cut;
}

esp_err_t rlp_storage_sd_mount(void) {
    esp_err_t err = rlp_sd_mount("/sdcard");
    s_info.sd_ok = (err == ESP_OK);
    if (s_info.sd_ok) {
        rlp_sd_get_space_mb(&s_info.sd_total_mb, &s_info.sd_free_mb);
        s_info.sd_layout_ready = (rlp_storage_ensure_sd_layout() == ESP_OK);
        if (format_was_cut()) rlp_log_event(RLP_LOG_WARN, "stor", "The card was not formatted to the end: format it again");
        rlp_log_event(RLP_LOG_INFO, "stor", "SD OK (%lu MB total, %lu MB free)",
                      (unsigned long)s_info.sd_total_mb, (unsigned long)s_info.sd_free_mb);
    } else {
        s_info.sd_layout_ready = false;
        s_info.sd_total_mb = s_info.sd_free_mb = 0;
    }
    return err;
}

void rlp_storage_sd_unmount(void) {
    rlp_sd_unmount();
    s_info.sd_ok = false;
    s_info.sd_layout_ready = false;
    s_info.sd_total_mb = s_info.sd_free_mb = 0;
}

esp_err_t rlp_storage_ensure_sd_layout(void) {
    if (!s_info.sd_ok) return ESP_ERR_INVALID_STATE;
    const char *dirs[] = {
        "/sdcard/firmware", "/sdcard/launcher"
    };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
        struct stat st;
        if (stat(dirs[i], &st) != 0) {
            if (mkdir(dirs[i], 0755) != 0) return ESP_FAIL;
        }
    }
    return ESP_OK;
}

bool rlp_storage_exists(const char *path) {
    if (!path) return false;
    struct stat st;
    return (stat(path, &st) == 0);
}

esp_err_t rlp_storage_write_atomic(const char *path, const void *data, size_t len) {
    if (!path || (!data && len > 0)) return ESP_ERR_INVALID_ARG;
    char tmp[160];
    int n = snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) return ESP_ERR_INVALID_SIZE;
    FILE *f = fopen(tmp, "wb");
    if (!f) return ESP_FAIL;
    size_t w = len > 0 ? fwrite(data, 1, len, f) : 0;
    /* The last bytes are written here: a full disk may only show now */
    if (fclose(f) != 0 || w != len) {
        unlink(tmp);
        return ESP_FAIL;
    }
    unlink(path);
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t rlp_storage_copy_file(const char *src_path, const char *dst_path) {
    if (!src_path || !dst_path) return ESP_ERR_INVALID_ARG;
    FILE *in = fopen(src_path, "rb");
    if (!in) return ESP_ERR_NOT_FOUND;
    char tmp[160];
    int n = snprintf(tmp, sizeof(tmp), "%s.tmp", dst_path);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) { fclose(in); return ESP_ERR_INVALID_SIZE; }
    FILE *out = fopen(tmp, "wb");
    if (!out) { fclose(in); return ESP_FAIL; }
    uint8_t buf[512];
    size_t r;
    bool ok = true;
    while ((r = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, r, out) != r) { ok = false; break; }
    }
    if (ferror(in)) ok = false;
    fclose(in);
    if (fclose(out) != 0) ok = false;
    if (!ok) { unlink(tmp); return ESP_FAIL; }
    unlink(dst_path);
    if (rename(tmp, dst_path) != 0) { unlink(tmp); return ESP_FAIL; }
    return ESP_OK;
}

const rlp_storage_info_t *rlp_storage_get_info(void) { return &s_info; }

void rlp_storage_refresh(void) {
    if (s_info.spiffs_ok) {
        size_t total = 0, used = 0;
        if (esp_spiffs_info("seerfs", &total, &used) == ESP_OK) {
            s_info.spiffs_total_kb = (uint32_t)(total / 1024);
            s_info.spiffs_used_kb = (uint32_t)(used / 1024);
            s_info.spiffs_free_kb = (total >= used) ? (uint32_t)((total - used) / 1024) : 0;
            s_info.spiffs_low_warn = (s_info.spiffs_free_kb < 8); /* 64 KB partition; the logs need up to 32 KB */
        }
    }
}

bool rlp_storage_is_protected(const char *path) {
    if (!path) return true;
    const char *base = strrchr(path, '/');
    base = base ? (base + 1) : path;
    const char *kProt[] = {
        "release_pub.pem", "release_pub.bak", "pending_pub.pem", "pending_pub.tmp",
        "config_backup.bin", "config_backup.tmp", "boot.log", "update_hist.log",
        "diag_last.txt"
    };
    for (size_t i = 0; i < sizeof(kProt) / sizeof(kProt[0]); ++i) {
        if (strcmp(base, kProt[i]) == 0) return true;
    }
    return false;
}

void rlp_storage_cleanup_temp_files(void) {
    DIR *d = opendir("/storage");
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        size_t l = strlen(ent->d_name);
        bool is_tmp = (l > 4 && (strcmp(ent->d_name + l - 4, ".tmp") == 0 ||
                                 (l > 5 && strcmp(ent->d_name + l - 5, ".part") == 0)));
        if (is_tmp) {
            char full[128];
            snprintf(full, sizeof(full), "/storage/%.64s", ent->d_name);
            unlink(full);
            rlp_log_event(RLP_LOG_INFO, "stor", "Cleaned stale temp file: %s", ent->d_name);
        }
    }
    closedir(d);
}

size_t rlp_storage_list_dir(const char *dir_path, rlp_file_entry_t *out, size_t max_out) {
    if (!dir_path || !out || max_out == 0) return 0;
    DIR *d = opendir(dir_path);
    if (!d) return 0;
    size_t count = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && count < max_out) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        snprintf(out[count].name, sizeof(out[count].name), "%.47s", ent->d_name);
        char full[300];
        snprintf(full, sizeof(full), "%.32s/%.255s", dir_path, ent->d_name);
        struct stat st;
        out[count].size_bytes = (stat(full, &st) == 0) ? (uint32_t)st.st_size : 0;
        count++;
    }
    closedir(d);
    return count;
}

esp_err_t rlp_storage_delete(const char *path) {
    if (!path) return ESP_ERR_INVALID_ARG;
    if (rlp_storage_is_protected(path)) {
        rlp_log_event(RLP_LOG_WARN, "stor", "Blocked delete of protected file: %s", path);
        return ESP_ERR_NOT_ALLOWED;
    }
    return (unlink(path) == 0) ? ESP_OK : ESP_FAIL;
}

bool rlp_storage_append_line(const char *path, const char *line, uint32_t max_bytes) {
    if (!path || !line) return false;
    struct stat st;
    const char *mode = "a";
    if (max_bytes > 0 && stat(path, &st) == 0 && (uint32_t)st.st_size > max_bytes) {
        mode = "w";
    }
    FILE *f = fopen(path, mode);
    if (!f) return false;
    fprintf(f, "%s\n", line);
    fclose(f);
    return true;
}

size_t rlp_storage_read_tail(const char *path, char *out_buf, size_t out_len) {
    if (!path || !out_buf || out_len < 2) return 0;
    FILE *f = fopen(path, "r");
    if (!f) { out_buf[0] = '\0'; return 0; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0) { fclose(f); out_buf[0] = '\0'; return 0; }
    long start = (sz > (long)(out_len - 1)) ? (sz - (long)(out_len - 1)) : 0;
    fseek(f, start, SEEK_SET);
    size_t n = fread(out_buf, 1, out_len - 1, f);
    out_buf[n] = '\0';
    fclose(f);
    return n;
}
