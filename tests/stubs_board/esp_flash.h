#pragma once
#include "esp_partition.h"
esp_err_t esp_flash_read(void *chip, void *out, uint32_t at, uint32_t n);
esp_err_t esp_flash_erase_region(void *chip, uint32_t at, uint32_t n);
