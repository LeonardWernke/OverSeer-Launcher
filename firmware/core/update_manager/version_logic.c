#include "update_manager/version_logic.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool parse_u16_part(const char **pp, uint16_t *out) {
    const char *p = *pp;
    if (!isdigit((unsigned char)*p)) return false;
    unsigned long val = 0;
    while (isdigit((unsigned char)*p)) {
        val = val * 10UL + (unsigned long)(*p - '0');
        if (val > 65535UL) return false;
        p++;
    }
    *out = (uint16_t)val;
    *pp = p;
    return true;
}

bool rlp_semver_parse(const char *str, rlp_semver_t *out) {
    if (!str || !out) return false;
    memset(out, 0, sizeof(*out));
    const char *p = str;
    if (*p == 'v' || *p == 'V') p++;

    if (!parse_u16_part(&p, &out->major)) return false;
    if (*p != '.') return false;
    p++;
    if (!parse_u16_part(&p, &out->minor)) return false;
    if (*p != '.') return false;
    p++;
    if (!parse_u16_part(&p, &out->patch)) return false;

    if (*p == '-') {
        p++;
        snprintf(out->prerelease, sizeof(out->prerelease), "%s", p);
    } else if (*p != '\0') {
        return false;
    }
    return true;
}

int rlp_semver_compare(const rlp_semver_t *a, const rlp_semver_t *b) {
    if (a->major != b->major) return (a->major < b->major) ? -1 : 1;
    if (a->minor != b->minor) return (a->minor < b->minor) ? -1 : 1;
    if (a->patch != b->patch) return (a->patch < b->patch) ? -1 : 1;
    /* Release > prerelease for identical major.minor.patch */
    bool a_pre = (a->prerelease[0] != '\0');
    bool b_pre = (b->prerelease[0] != '\0');
    if (a_pre != b_pre) return a_pre ? -1 : 1;
    return strcmp(a->prerelease, b->prerelease);
}

rlp_compat_result_t rlp_check_compatibility(
    const rlp_fw_meta_t *candidate,
    const char *device_hw_id,
    uint16_t bootloader_major) {
    if (!candidate || !device_hw_id) return RLP_COMPAT_ERR_HW_MISMATCH;
    rlp_semver_t v;
    if (!rlp_semver_parse(candidate->version, &v)) return RLP_COMPAT_ERR_BAD_VERSION;
    if (strcmp(candidate->hw_id, device_hw_id) != 0) return RLP_COMPAT_ERR_HW_MISMATCH;
    if (bootloader_major < candidate->min_bootloader_major) return RLP_COMPAT_ERR_BOOTLOADER_OLD;
    return RLP_COMPAT_OK;
}

rlp_compat_result_t rlp_check_update_eligible(
    const rlp_fw_meta_t *current,
    const rlp_fw_meta_t *candidate,
    const char *device_hw_id,
    uint16_t bootloader_major) {
    rlp_compat_result_t base = rlp_check_compatibility(candidate, device_hw_id, bootloader_major);
    if (base != RLP_COMPAT_OK) return base;
    if (!current) return RLP_COMPAT_OK;

    rlp_semver_t cur_v, cand_v;
    if (!rlp_semver_parse(current->version, &cur_v) ||
        !rlp_semver_parse(candidate->version, &cand_v)) {
        return RLP_COMPAT_ERR_BAD_VERSION;
    }
    if (rlp_semver_compare(&cand_v, &cur_v) < 0) return RLP_COMPAT_ERR_DOWNGRADE;
    if (rlp_semver_compare(&cand_v, &cur_v) == 0 &&
        candidate->build_number < current->build_number) {
        return RLP_COMPAT_ERR_DOWNGRADE;
    }
    return RLP_COMPAT_OK;
}

const char *rlp_compat_str(rlp_compat_result_t res) {
    switch (res) {
        case RLP_COMPAT_OK:                 return "COMPATIBLE";
        case RLP_COMPAT_ERR_HW_MISMATCH:    return "HW_MISMATCH";
        case RLP_COMPAT_ERR_BOOTLOADER_OLD: return "BOOTLOADER_OLD";
        case RLP_COMPAT_ERR_BAD_VERSION:    return "BAD_VERSION";
        case RLP_COMPAT_ERR_DOWNGRADE:      return "DOWNGRADE_BLOCKED";
        default:                            return "UNKNOWN";
    }
}
