#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef enum { ESP_PARTITION_TYPE_DATA = 1 } esp_partition_type_t;
typedef enum { ESP_PARTITION_SUBTYPE_DATA_NVS = 2, ESP_PARTITION_SUBTYPE_DATA_SPIFFS = 0x82 } esp_partition_subtype_t;
typedef struct { uint32_t address, size; char label[17]; } esp_partition_t;
const esp_partition_t *esp_partition_find_first(esp_partition_type_t t, esp_partition_subtype_t s, const char *label);
esp_err_t esp_partition_read(const esp_partition_t *p, size_t at, void *out, size_t n);
esp_err_t esp_partition_read_raw(const esp_partition_t *p, size_t at, void *out, size_t n);
esp_err_t esp_partition_write_raw(const esp_partition_t *p, size_t at, const void *d, size_t n);
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t at, size_t n);
