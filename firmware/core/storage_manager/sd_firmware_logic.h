#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RLP_SD_FW_MAX_FILES       24U
#define RLP_SD_FW_NAME_MAX        63U
#define RLP_SD_FW_SIG_MAX         128U

#define RLP_SD_FW_IMG_MAGIC       0xE9U
/* Chip number in the image header: the chip this launcher is built for */
#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#define RLP_SD_FW_CHIP ((uint32_t)CONFIG_IDF_FIRMWARE_CHIP_ID)
#else
#define RLP_SD_FW_CHIP 0x0000U
#endif
#define RLP_SD_FW_APP_DESC_OFFSET 32U
#define RLP_SD_FW_APP_DESC_MAGIC  0xABCD5432U
/* Image header (24) + first segment header (8) + app descriptor (256). */
#define RLP_SD_FW_HEADER_MIN_LEN  288U
#define RLP_SD_FW_SHA256_LEN      32U

#define RLP_SD_FW_PART_TABLE_OFF   0x8000U
#define RLP_SD_FW_PART_ENTRY_SIZE  32U
#define RLP_SD_FW_PART_MAX_ENTRIES 95U

typedef bool (*rlp_sd_fw_read_fn)(void *ctx, uint32_t off, void *buf, size_t len);

typedef enum {
    RLP_SD_FW_KIND_PLAIN = 0,
    RLP_SD_FW_KIND_FULL_FLASH,
} rlp_sd_fw_kind_t;

typedef enum {
    RLP_SD_LOC_OK = 0,
    RLP_SD_LOC_NOT_APP,
    RLP_SD_LOC_WRONG_CHIP,
    RLP_SD_LOC_BAD_TABLE,
    RLP_SD_LOC_NO_APP,
    RLP_SD_LOC_DAMAGED,
} rlp_sd_fw_locate_err_t;

typedef enum {
    RLP_SD_NAME_OK = 0,
    RLP_SD_NAME_IGNORE,
    RLP_SD_NAME_TOO_LONG,
} rlp_sd_name_result_t;

typedef struct {
    bool valid;
    char app_name[32];
    char app_version[32];
} rlp_sd_fw_header_t;

typedef struct {
    rlp_sd_fw_kind_t   kind;
    uint32_t           app_offset;
    uint32_t           app_size;
    rlp_sd_fw_header_t header;
    uint8_t            elf_sha256[RLP_SD_FW_SHA256_LEN];
    bool               has_data_fs;
} rlp_sd_fw_app_info_t;

typedef enum {
    RLP_SD_SIG_OK = 0,
    RLP_SD_SIG_NO_PUBKEY,
    RLP_SD_SIG_REVOKED_KEY,
    RLP_SD_SIG_INVALID,
    RLP_SD_SIG_ERROR,
} rlp_sd_sig_result_t;

typedef enum {
    RLP_SD_ALLOW_SIGNED = 0,
    RLP_SD_ALLOW_UNSIGNED,
    RLP_SD_DENY_UNSIGNED_DISABLED,
    RLP_SD_DENY_BAD_SIG,
    RLP_SD_DENY_NO_PUBKEY,
    RLP_SD_DENY_REVOKED_KEY,
    RLP_SD_DENY_SIG_ERROR,
} rlp_sd_install_decision_t;

rlp_sd_name_result_t rlp_sd_fw_check_name(const char *name);

/* Upload names: letters, digits, dot, dash, underscore; "x.bin" or "x.bin.sig". */
bool rlp_sd_fw_upload_name_ok(const char *name);

bool rlp_sd_fw_parse_header(const uint8_t *buf, size_t len, rlp_sd_fw_header_t *out);

rlp_sd_fw_locate_err_t rlp_sd_fw_locate_app(rlp_sd_fw_read_fn read_fn,
                                            void *ctx,
                                            uint32_t file_size,
                                            rlp_sd_fw_app_info_t *out);

const char *rlp_sd_fw_locate_err_str(rlp_sd_fw_locate_err_t err);

bool rlp_sd_fw_same_build(const uint8_t a[RLP_SD_FW_SHA256_LEN],
                          const uint8_t b[RLP_SD_FW_SHA256_LEN]);

rlp_sd_install_decision_t rlp_sd_fw_decide_install(bool has_sig,
                                                   rlp_sd_sig_result_t sig_res,
                                                   bool unsigned_allowed);

bool rlp_sd_fw_decision_allows(rlp_sd_install_decision_t decision);

const char *rlp_sd_fw_decision_str(rlp_sd_install_decision_t decision);

#ifdef __cplusplus
}
#endif
