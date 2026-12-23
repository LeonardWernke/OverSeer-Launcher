#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#endif

#define RLP_SPACE_OFFSET     0x170000U
#if CONFIG_ESPTOOLPY_FLASHSIZE_16MB
#define RLP_SPACE_SIZE       0xE90000U /* 14912 KB */
#else
#define RLP_SPACE_SIZE       0x290000U /* 2624 KB */
#endif
#define RLP_SPACE_MAX_DATA   3U
#define RLP_SPACE_LABEL_MAX  16U
#define RLP_SPACE_TABLE_LEN  0xC00U
/* The app's own settings partition ("nvs"). Its place never changes, so an update of the app
 * finds its settings again. */
#define RLP_SPACE_NVS_SIZE   0x5000U
#define RLP_SPACE_NVS_OFFSET (RLP_SPACE_SIZE - RLP_SPACE_NVS_SIZE)
/* Name of the launcher's settings partition in the table while the app has its own. */
#define RLP_SPACE_HOME_NVS   "seernvs"
/* A large app also uses the launcher's space (app_wide.h). Offsets of data stay relative to
 * RLP_SPACE_OFFSET; the app itself starts RLP_WIDE_HEAD bytes earlier. */
#define RLP_WIDE_HEAD        0x160000U
#define RLP_WIDE_NVS_OFFSET  0x26B000U
#define RLP_WIDE_SPACE       (RLP_WIDE_HEAD + RLP_WIDE_NVS_OFFSET) /* 3884 KB for the app and its data */
#define RLP_WIDE_LOADER      0x3F0000U
#define RLP_WIDE_SEERFS      0x3E0000U
#define RLP_HOME_SEERFS      0x160000U
#define RLP_SPACE_DATA_MIN   0x10000U  /* Smallest useful empty data partition */

typedef struct {
    char     label[RLP_SPACE_LABEL_MAX + 1U];
    uint8_t  subtype;     /* 0x81 FAT, 0x82 SPIFFS, 0x83 LittleFS */
    uint32_t size;        /* Wanted size in, granted size out */
    uint32_t offset;      /* Out: offset inside the app space */
    bool     has_content; /* The image ships data for it: it must keep its full size */
} rlp_space_data_t;

typedef struct {
    uint32_t         app_size; /* Out: size of the app slot */
    uint8_t          count;
    rlp_space_data_t data[RLP_SPACE_MAX_DATA];
    bool             own_nvs;  /* Wanted in, granted out: large apps share the launcher's settings partition */
    bool             wide;     /* In: plan for a large app. It always has its own settings partition */
} rlp_space_plan_t;

typedef enum {
    RLP_SPACE_OK = 0,
    RLP_SPACE_APP_TOO_BIG,
    RLP_SPACE_DATA_TOO_BIG, /* Fits only without its data files */
    RLP_SPACE_BAD_INPUT,
} rlp_space_err_t;

/* Offset of the app's settings partition, which is also where its data ends. */
uint32_t rlp_space_nvs_at(const rlp_space_plan_t *plan);

/* Data goes to the end of the space, so its place is known before the app length is.
 * Empty data partitions shrink (then disappear) when space is short. app_len must be > 0. */
rlp_space_err_t rlp_space_plan(uint32_t app_len, rlp_space_plan_t *plan);

typedef void (*rlp_space_md5_fn)(const uint8_t *data, size_t len, uint8_t out[16]);
/* Build the 0xC00-byte table. App data comes before the launcher's own storage, because apps
 * open the first SPIFFS partition they find. */
bool rlp_space_build_table(const rlp_space_plan_t *plan, rlp_space_md5_fn md5,
                           uint8_t out[RLP_SPACE_TABLE_LEN]);

/* All areas with app data: the data partitions, then the settings partition. False: no such part. */
bool   rlp_space_part(const rlp_space_plan_t *plan, uint8_t index, rlp_space_data_t *out);

size_t rlp_space_encode(const rlp_space_plan_t *plan, uint8_t *out, size_t cap);
bool   rlp_space_decode(const uint8_t *in, size_t len, rlp_space_plan_t *plan);
