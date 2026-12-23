#pragma once
#include <stdint.h>
#include "esp_err.h"

esp_err_t rlp_sd_mount(const char *mount_point);
void      rlp_sd_unmount(void);
void      rlp_sd_get_space_mb(uint32_t *out_total_mb, uint32_t *out_free_mb);
