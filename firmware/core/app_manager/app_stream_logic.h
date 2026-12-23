#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_manager/app_space_logic.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RLP_STR_KEPT_LABEL "seer-kept" /* Name of the app partition in such a copy */
#define RLP_STR_IMG_MAGIC        0xE9U
/* Chip number in the image header: the chip this launcher is built for */
#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#define RLP_STR_CHIP ((uint32_t)CONFIG_IDF_FIRMWARE_CHIP_ID)
#else
#define RLP_STR_CHIP 0x0000U
#endif
#define RLP_STR_APP_DESC_OFF     32U
#define RLP_STR_APP_DESC_MAGIC   0xABCD5432U
#define RLP_STR_HDR_MIN_LEN      288U
#define RLP_STR_SHA256_LEN       32U
#define RLP_STR_PART_TABLE_OFF   0x8000U
#define RLP_STR_PART_ENTRY_SIZE  32U
#define RLP_STR_PART_MAX_ENTRIES 95U

typedef enum {
    RLP_STR_KIND_UNKNOWN = 0,
    RLP_STR_KIND_PLAIN,
    RLP_STR_KIND_FULL_FLASH,
} rlp_str_kind_t;

typedef enum {
    RLP_STR_OK = 0,
    RLP_STR_ERR_NOT_APP,
    RLP_STR_ERR_WRONG_CHIP,
    RLP_STR_ERR_BAD_TABLE,
    RLP_STR_ERR_NO_APP,
    RLP_STR_ERR_DAMAGED,
    RLP_STR_ERR_TRUNCATED,
    RLP_STR_ERR_ABORTED,
} rlp_str_err_t;

typedef struct {
    char     label[RLP_SPACE_LABEL_MAX + 1U];
    uint8_t  subtype;
    uint32_t file_offset;
    uint32_t size;
} rlp_str_data_part_t;

typedef struct {
    rlp_str_kind_t      kind;
    char                app_name[32];
    char                app_version[32];
    uint8_t             elf_sha256[RLP_STR_SHA256_LEN];
    bool                kept;      /* Copy of an app that was installed here */
    uint32_t            app_file_offset;
    uint32_t            app_part_size; /* 0 for plain images */
    bool                hash_appended;
    uint8_t             data_count;
    rlp_str_data_part_t data[RLP_SPACE_MAX_DATA];
} rlp_str_header_t;

typedef struct {
    bool (*on_header)(void *user, const rlp_str_header_t *hdr);
    bool (*on_write_app)(void *user, uint32_t off, const uint8_t *data, size_t len);
    bool (*on_write_data)(void *user, uint8_t index, uint32_t off, const uint8_t *data, size_t len);
    bool (*on_done)(void *user, uint32_t app_len, const uint32_t data_len[RLP_SPACE_MAX_DATA]);
} rlp_str_cbs_t;

typedef enum {
    RLP_STR_ST_START = 0,
    RLP_STR_ST_SKIP_TABLE,
    RLP_STR_ST_READ_TABLE,
    RLP_STR_ST_SKIP_APP,
    RLP_STR_ST_APP_HDR,
    RLP_STR_ST_APP_SEG_DATA,
    RLP_STR_ST_APP_SEG_HDR,
    RLP_STR_ST_APP_TAIL,
    RLP_STR_ST_DATA_SKIP,
    RLP_STR_ST_DATA_READ,
    RLP_STR_ST_DRAIN,
    RLP_STR_ST_ERROR,
} rlp_str_state_t;

typedef struct {
    rlp_str_cbs_t    cbs;
    void            *user;
    rlp_str_state_t  state;
    rlp_str_err_t    err;
    rlp_str_header_t hdr;
    uint32_t         file_pos;

    uint8_t          buf[RLP_STR_HDR_MIN_LEN];
    uint32_t         buf_pos;

    /* Partition table scan */
    uint8_t          tbl_idx;
    uint8_t          best_prio;
    bool             have_app;
    uint32_t         tbl_end_off;

    /* App image parsing */
    uint8_t          seg_count;
    uint8_t          seg_idx;
    uint32_t         seg_rem;
    uint32_t         app_pos;
    uint32_t         tail_rem;
    uint32_t         app_len;
    bool             app_done;
    bool             hdr_emitted;

    /* Data partition streaming */
    uint8_t          data_idx;
    uint32_t         data_pos;
    uint32_t         data_written[RLP_SPACE_MAX_DATA];
    bool             done_emitted;
} rlp_stream_t;

void          rlp_stream_init(rlp_stream_t *s, const rlp_str_cbs_t *cbs, void *user);
rlp_str_err_t rlp_stream_feed(rlp_stream_t *s, const uint8_t *data, size_t len);
rlp_str_err_t rlp_stream_finish(rlp_stream_t *s);
const char   *rlp_stream_err_str(rlp_str_err_t err);

#ifdef __cplusplus
}
#endif
