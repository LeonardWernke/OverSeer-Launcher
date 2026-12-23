#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t major;
    uint16_t minor;
    uint16_t patch;
    char     prerelease[16];
} rlp_semver_t;

typedef struct {
    char     version[32];
    uint32_t build_number;
    char     build_date[24];
    char     hw_id[24];
    char     channel[12];
    uint16_t min_bootloader_major;
    char     sha256_prefix[17];
} rlp_fw_meta_t;

typedef enum {
    RLP_COMPAT_OK = 0,
    RLP_COMPAT_ERR_HW_MISMATCH,
    RLP_COMPAT_ERR_BOOTLOADER_OLD,
    RLP_COMPAT_ERR_BAD_VERSION,
    RLP_COMPAT_ERR_DOWNGRADE,
} rlp_compat_result_t;

bool rlp_semver_parse(const char *str, rlp_semver_t *out);
int  rlp_semver_compare(const rlp_semver_t *a, const rlp_semver_t *b);
rlp_compat_result_t rlp_check_compatibility(
    const rlp_fw_meta_t *candidate,
    const char *device_hw_id,
    uint16_t bootloader_major);
rlp_compat_result_t rlp_check_update_eligible(
    const rlp_fw_meta_t *current,
    const rlp_fw_meta_t *candidate,
    const char *device_hw_id,
    uint16_t bootloader_major);
const char *rlp_compat_str(rlp_compat_result_t res);
