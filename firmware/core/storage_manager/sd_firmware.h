#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "storage_manager/sd_firmware_logic.h"

typedef struct {
    char                   name[RLP_SD_FW_NAME_MAX + 1];
    uint32_t               size_bytes;
    uint32_t               app_size;
    bool                   full_flash;
    bool                   has_data_fs;
    bool                   too_big;
    bool                   installed;
    bool                   has_sig;
    bool                   header_valid;
    rlp_sd_fw_locate_err_t loc_err;
    char                   app_name[32];
    char                   app_version[32];
} rlp_sd_fw_entry_t;

void rlp_sd_fw_init(void);
size_t rlp_sd_fw_scan(rlp_sd_fw_entry_t *out, size_t max_out, uint32_t *out_skipped_long);
esp_err_t rlp_sd_fw_rescan_mount(rlp_sd_fw_entry_t *out, size_t max_out,
                                 size_t *out_count, uint32_t *out_skipped_long);
/* Cached check: true when the installed app has a matching file in /sdcard/firmware. */
bool rlp_sd_fw_has_installed(void);
void rlp_sd_fw_note_installed(bool on_card);
/* Looks on the card for the file of the installed app, by its build ID. Takes a moment. */
bool rlp_sd_fw_find_installed(char *out, size_t cap);
