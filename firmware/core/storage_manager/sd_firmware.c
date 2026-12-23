#include "storage_manager/sd_firmware.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "app_manager/app_download.h"
#include "app_manager/app_updates.h"
#include "app_manager/app_install.h"
#include "app_manager/app_wide.h"
#include "app_manager/app_space.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "storage_manager/launcher_backup.h"
#include "storage_manager/storage_manager.h"
#include "update_manager/update_manager.h"

#define RLP_SD_FW_DIR "/sdcard/firmware"

static volatile bool s_inst_on_card = false;
static volatile bool s_inst_known = false;

bool rlp_sd_fw_has_installed(void) {
    return s_inst_known && s_inst_on_card && rlp_storage_sd_available();
}

void rlp_sd_fw_note_installed(bool on_card) {
    s_inst_on_card = on_card;
    s_inst_known = true;
}

static bool file_read_at(void *ctx, uint32_t off, void *buf, size_t len) {
    FILE *f = (FILE *)ctx;
    if (!f || !buf || off > (uint32_t)LONG_MAX) return false;
    if (fseek(f, (long)off, SEEK_SET) != 0) return false;
    return fread(buf, 1, len, f) == len;
}

void rlp_sd_fw_init(void) {
}

/* Build ID of the installed app. */
static bool installed_sha(uint8_t out[RLP_SD_FW_SHA256_LEN]) {
    memset(out, 0, RLP_SD_FW_SHA256_LEN);
    if (!rlp_update_get_status()->alt_img_valid) return false;
    if (rlp_wide_app(NULL)) { /* The first part of a large app is on the card */
        FILE *f = fopen(RLP_WIDE_APP_PATH, "rb");
        const bool ok = f && file_read_at(f, RLP_SD_FW_APP_DESC_OFFSET + 144U, out, RLP_SD_FW_SHA256_LEN);
        if (f) fclose(f);
        return ok;
    }
    const esp_partition_t *alt = rlp_space_supported() ? rlp_space_region() : esp_ota_get_next_update_partition(NULL);
    esp_app_desc_t desc;
    if (!alt || esp_ota_get_partition_description(alt, &desc) != ESP_OK) return false;
    memcpy(out, desc.app_elf_sha256, RLP_SD_FW_SHA256_LEN);
    return true;
}

bool rlp_sd_fw_find_installed(char *out, size_t cap) {
    uint8_t want[RLP_SD_FW_SHA256_LEN];
    if (!out || cap == 0U) return false;
    out[0] = '\0';
    if (!rlp_storage_sd_available()) return false;
    DIR *d = installed_sha(want) ? opendir(RLP_SD_FW_DIR) : NULL;
    bool found = false;
    struct dirent *ent;
    while (d && !found && (ent = readdir(d)) != NULL) {
        char path[128];
        if (rlp_sd_fw_check_name(ent->d_name) != RLP_SD_NAME_OK) continue;
        const int n = snprintf(path, sizeof(path), "%s/%s", RLP_SD_FW_DIR, ent->d_name);
        if (n <= 0 || (size_t)n >= sizeof(path) || (size_t)n >= cap) continue;
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < (long)RLP_SD_FW_HEADER_MIN_LEN) continue;
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        rlp_sd_fw_app_info_t info;
        found = rlp_sd_fw_locate_app(file_read_at, f, (uint32_t)st.st_size, &info) == RLP_SD_LOC_OK &&
                rlp_sd_fw_same_build(info.elf_sha256, want);
        fclose(f);
        if (found) snprintf(out, cap, "%s", path);
    }
    if (d) closedir(d);
    rlp_sd_fw_note_installed(found);
    return found;
}

size_t rlp_sd_fw_scan(rlp_sd_fw_entry_t *out, size_t max_out, uint32_t *out_skipped_long) {
    if (out_skipped_long) *out_skipped_long = 0;
    if (!out || max_out == 0 || rlp_inst_is_busy() || !rlp_storage_sd_available()) {
        return 0;
    }
    if (max_out > RLP_SD_FW_MAX_FILES) max_out = RLP_SD_FW_MAX_FILES;

    DIR *d = opendir(RLP_SD_FW_DIR);
    if (!d) {
        rlp_sd_fw_note_installed(false);
        return 0;
    }

    uint8_t alt_sha[RLP_SD_FW_SHA256_LEN];
    const bool have_alt_sha = installed_sha(alt_sha);

    size_t count = 0;
    uint32_t skipped = 0;
    bool found_installed = false;
    struct dirent *ent;
    char path[128];
    while ((ent = readdir(d)) != NULL) {
        rlp_sd_name_result_t nr = rlp_sd_fw_check_name(ent->d_name);
        if (nr == RLP_SD_NAME_TOO_LONG) {
            skipped++;
            continue;
        }
        if (nr != RLP_SD_NAME_OK || count >= max_out) {
            continue;
        }

        int n = snprintf(path, sizeof(path), "%s/%s", RLP_SD_FW_DIR, ent->d_name);
        if (n <= 0 || (size_t)n >= sizeof(path)) continue;

        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (st.st_size < 0 || (uint64_t)st.st_size > (uint64_t)LONG_MAX) continue;

        rlp_sd_fw_entry_t *e = &out[count];
        memset(e, 0, sizeof(*e));
        snprintf(e->name, sizeof(e->name), "%.63s", ent->d_name);
        e->size_bytes = (uint32_t)st.st_size;

        if (e->size_bytes < RLP_SD_FW_HEADER_MIN_LEN) {
            e->loc_err = RLP_SD_LOC_NOT_APP;
        } else {
            FILE *f = fopen(path, "rb");
            if (!f) {
                e->loc_err = RLP_SD_LOC_DAMAGED;
            } else {
                rlp_sd_fw_app_info_t info;
                rlp_sd_fw_locate_err_t lerr = rlp_sd_fw_locate_app(file_read_at, f, e->size_bytes, &info);
                fclose(f);
                e->loc_err = lerr;
                if (lerr == RLP_SD_LOC_OK) {
                    e->app_size = info.app_size;
                    e->full_flash = (info.kind == RLP_SD_FW_KIND_FULL_FLASH);
                    e->has_data_fs = info.has_data_fs;
                    e->too_big = info.app_size > rlp_wide_max_bytes();
                    e->header_valid = !e->too_big;
                    e->installed = (have_alt_sha && rlp_sd_fw_same_build(info.elf_sha256, alt_sha));
                    if (e->installed) found_installed = true;
                    snprintf(e->app_name, sizeof(e->app_name), "%s", info.header.app_name);
                    snprintf(e->app_version, sizeof(e->app_version), "%s", info.header.app_version);
                }
            }
        }

        n = snprintf(path, sizeof(path), "%s/%s.sig", RLP_SD_FW_DIR, ent->d_name);
        if (n > 0 && (size_t)n < sizeof(path)) {
            struct stat sst;
            e->has_sig = (stat(path, &sst) == 0 && S_ISREG(sst.st_mode));
        }
        count++;
    }

    closedir(d);
    rlp_sd_fw_note_installed(found_installed);
    if (out_skipped_long) *out_skipped_long = skipped;
    return count;
}

esp_err_t rlp_sd_fw_rescan_mount(rlp_sd_fw_entry_t *out, size_t max_out,
                                 size_t *out_count, uint32_t *out_skipped_long) {
    if (out_count) *out_count = 0;
    if (out_skipped_long) *out_skipped_long = 0;
    if (!rlp_launcher_bkp_yield()) return ESP_ERR_INVALID_STATE;
    if (!rlp_update_claim_op(RLP_FLASH_OP_SD_CARD)) return ESP_ERR_INVALID_STATE;
    rlp_dl_suspend();
    if (rlp_dl_running() > 0U || rlp_upd_busy()) { /* Files are still open */
        rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
        return ESP_ERR_INVALID_STATE;
    }
    rlp_storage_sd_unmount();
    esp_err_t err = rlp_storage_sd_mount();
    rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
    if (err != ESP_OK) return err;
    size_t n = rlp_sd_fw_scan(out, max_out, out_skipped_long);
    if (out_count) *out_count = n;
    return ESP_OK;
}
