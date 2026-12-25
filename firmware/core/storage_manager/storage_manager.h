#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define RLP_FILE_MAX_LIST 16

typedef enum {
    RLP_STORE_NVS = 0,     /* Trusted config & security state */
    RLP_STORE_SPIFFS,      /* Small persistent files & system logs */
    RLP_STORE_SD,          /* Optional removable expansion storage (/sdcard) */
} rlp_storage_backend_t;

typedef struct {
    char     name[48];
    uint32_t size_bytes;
} rlp_file_entry_t;

typedef struct {
    bool     nvs_ok;
    bool     restore_cut; /* A power cut stopped rlp_sf_restore(): all settings are at default */
    bool     nvs_damaged; /* Cannot be opened, but OverSeer's settings are in it: the owner decides */
    bool     spiffs_ok;
    uint32_t spiffs_total_kb;
    uint32_t spiffs_used_kb;
    uint32_t spiffs_free_kb;
    bool     spiffs_low_warn;
    bool     sd_ok;
    bool     sd_layout_ready;
    uint32_t sd_total_mb;
    uint32_t sd_free_mb;
} rlp_storage_info_t;

esp_err_t rlp_storage_init(void);
/* Only with nvs_damaged: erases all settings, the vault too. Then restart. */
esp_err_t rlp_storage_erase_settings(void);
const rlp_storage_info_t *rlp_storage_get_info(void);
void rlp_storage_refresh(void);

/* Storage abstraction & future SD-card expansion interfaces */
bool rlp_storage_sd_available(void);
/* Moves the launcher's files (64 KB) to another place in flash. The caller changes the table. */
esp_err_t rlp_storage_move_files(uint32_t address);
esp_err_t rlp_storage_sd_mount(void);
void rlp_storage_sd_unmount(void);
esp_err_t rlp_storage_ensure_sd_layout(void);
bool rlp_storage_exists(const char *path);
esp_err_t rlp_storage_write_atomic(const char *path, const void *data, size_t len);
esp_err_t rlp_storage_copy_file(const char *src_path, const char *dst_path);

bool rlp_storage_is_protected(const char *path);
void rlp_storage_cleanup_temp_files(void);
size_t rlp_storage_list_dir(const char *dir_path, rlp_file_entry_t *out, size_t max_out);
esp_err_t rlp_storage_delete(const char *path);
bool rlp_storage_append_line(const char *path, const char *line, uint32_t max_bytes);
size_t rlp_storage_read_tail(const char *path, char *out_buf, size_t out_len);
