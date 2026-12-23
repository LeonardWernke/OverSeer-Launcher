#pragma once
#include <stdint.h>
#include "esp_err.h"

esp_err_t rlp_sd_mount(const char *mount_point);
void      rlp_sd_unmount(void);
/* Erases EVERYTHING on the card, not only the list of files, and makes a new, empty file system.
 * Also works on a card without a readable file system. tick is called every few seconds at most.
 * ESP_ERR_INVALID_RESPONSE: the card is empty now, but its old content was not erased. */
esp_err_t rlp_sd_erase_all(const char *mount_point, void (*tick)(void));
void      rlp_sd_get_space_mb(uint32_t *out_total_mb, uint32_t *out_free_mb);
