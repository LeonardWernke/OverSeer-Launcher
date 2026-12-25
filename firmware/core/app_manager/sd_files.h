#pragma once
/* File manager for the SD card. Paths are absolute below /sdcard; ".." is refused. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define RLP_FM_PATH_MAX 200U
#define RLP_FM_NAME_MAX 95U

typedef struct { char name[RLP_FM_NAME_MAX + 1U]; uint32_t size; bool is_dir; } rlp_fm_entry_t;

typedef struct {
    bool      busy;
    uint8_t   pct;
    char      msg[64];
    esp_err_t last_err;
} rlp_fm_status_t;

bool      rlp_fm_path_ok(const char *path);
/* Folders first, then names ignoring case. Returns the count, *total has all entries. */
size_t    rlp_fm_list(const char *dir, size_t first, rlp_fm_entry_t *out, size_t max, bool only_bin, size_t *total);
esp_err_t rlp_fm_mkdir(const char *path);
esp_err_t rlp_fm_rename(const char *from, const char *to);
/* Background jobs: copy, move, delete with everything inside. One at a time. */
esp_err_t rlp_fm_start_copy(const char *from, const char *to_dir, bool move);
esp_err_t rlp_fm_start_delete(const char *path);
/* One file: makes <path>.enc and overwrites the readable one, or the other way round. Only with the open vault.
 * ESP_ERR_NOT_FOUND: no key yet. The board makes it and shows its code, see Secrets vault. */
esp_err_t rlp_fm_start_seal(const char *path);
esp_err_t rlp_fm_start_unseal(const char *path);
/* At the start: overwrites what a decryption left behind when the power failed. */
void      rlp_fm_clean_left(void);
void      rlp_fm_cancel(void);
void      rlp_fm_get_status(rlp_fm_status_t *out);
