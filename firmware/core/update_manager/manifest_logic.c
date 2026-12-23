#include "update_manager/manifest_logic.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "cJSON.h"

static bool is_valid_sha256_hex(const char *s) {
    if (!s || strlen(s) != 64) return false;
    for (int i = 0; i < 64; ++i) {
        if (!isxdigit((unsigned char)s[i])) return false;
    }
    return true;
}

static bool is_safe_filename(const char *s) {
    if (!s || s[0] == '\0') return false;
    if (strstr(s, "..") || strchr(s, '/') || strchr(s, '\\')) return false;
    for (const char *p = s; *p; ++p) {
        if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_' && *p != '.') return false;
    }
    return true;
}

bool rlp_manifest_parse_json(const char *json_text, rlp_manifest_t *out) {
    if (!json_text || !out) return false;
    memset(out, 0, sizeof(*out));
    cJSON *root = cJSON_Parse(json_text);
    if (!cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        return false;
    }

    cJSON *ver   = cJSON_GetObjectItem(root, "version");
    cJSON *bld   = cJSON_GetObjectItem(root, "build_number");
    cJSON *board = cJSON_GetObjectItem(root, "target_board");
    cJSON *rmin  = cJSON_GetObjectItem(root, "hw_rev_min");
    cJSON *rmax  = cJSON_GetObjectItem(root, "hw_rev_max");
    cJSON *mfw   = cJSON_GetObjectItem(root, "min_fw_version");
    cJSON *mbl   = cJSON_GetObjectItem(root, "min_bootloader_major");
    cJSON *chan  = cJSON_GetObjectItem(root, "channel");
    cJSON *bfn   = cJSON_GetObjectItem(root, "binary_filename");
    cJSON *bsz   = cJSON_GetObjectItem(root, "binary_size");
    cJSON *sha   = cJSON_GetObjectItem(root, "sha256");
    cJSON *sig   = cJSON_GetObjectItem(root, "signature_filename");

    if (cJSON_IsString(ver))   snprintf(out->version, sizeof(out->version), "%s", ver->valuestring);
    if (cJSON_IsNumber(bld))   out->build_number = (uint32_t)bld->valuedouble;
    if (cJSON_IsString(board)) snprintf(out->target_board, sizeof(out->target_board), "%s", board->valuestring);
    out->hw_rev_min = cJSON_IsNumber(rmin) ? (uint16_t)rmin->valuedouble : 0;
    out->hw_rev_max = cJSON_IsNumber(rmax) ? (uint16_t)rmax->valuedouble : 9999;
    if (cJSON_IsString(mfw))   snprintf(out->min_fw_version, sizeof(out->min_fw_version), "%s", mfw->valuestring);
    out->min_bootloader_major = cJSON_IsNumber(mbl) ? (uint16_t)mbl->valuedouble : 1;
    if (cJSON_IsString(chan))  snprintf(out->channel, sizeof(out->channel), "%s", chan->valuestring);
    if (cJSON_IsString(bfn))   snprintf(out->binary_filename, sizeof(out->binary_filename), "%s", bfn->valuestring);
    if (cJSON_IsNumber(bsz))   out->binary_size = (uint32_t)bsz->valuedouble;
    if (cJSON_IsString(sha))   snprintf(out->sha256, sizeof(out->sha256), "%s", sha->valuestring);
    if (cJSON_IsString(sig))   snprintf(out->signature_filename, sizeof(out->signature_filename), "%s", sig->valuestring);

    cJSON_Delete(root);
    return true;
}

rlp_manifest_result_t rlp_manifest_validate(
    const rlp_manifest_t *m,
    const rlp_fw_meta_t *current_fw,
    const char *device_hw_id,
    uint16_t device_hw_rev,
    uint16_t bootloader_major,
    uint32_t max_ota_bytes,
    const char *preferred_channel) {
    if (!m || !device_hw_id) return RLP_MAN_ERR_PARSE;
    if (m->version[0] == '\0' || m->target_board[0] == '\0' ||
        m->binary_filename[0] == '\0' || m->binary_size == 0 || m->sha256[0] == '\0') {
        return RLP_MAN_ERR_MISSING_FIELD;
    }
    if (!is_safe_filename(m->binary_filename)) return RLP_MAN_ERR_MISSING_FIELD;
    if (m->signature_filename[0] != '\0' && !is_safe_filename(m->signature_filename)) {
        return RLP_MAN_ERR_MISSING_FIELD;
    }
    if (!is_valid_sha256_hex(m->sha256)) return RLP_MAN_ERR_BAD_SHA256;

    rlp_semver_t cand_v;
    if (!rlp_semver_parse(m->version, &cand_v)) return RLP_MAN_ERR_BAD_VERSION;
    if (strcmp(m->target_board, device_hw_id) != 0) return RLP_MAN_ERR_BOARD_MISMATCH;
    if (device_hw_rev < m->hw_rev_min || device_hw_rev > m->hw_rev_max) return RLP_MAN_ERR_HW_REV;
    if (bootloader_major < m->min_bootloader_major) return RLP_MAN_ERR_BOOTLOADER_OLD;
    if (max_ota_bytes > 0 && m->binary_size > max_ota_bytes) return RLP_MAN_ERR_SIZE_OVERFLOW;

    if (preferred_channel && strcmp(preferred_channel, "stable") == 0 &&
        m->channel[0] != '\0' && strcmp(m->channel, "stable") != 0) {
        return RLP_MAN_ERR_CHANNEL;
    }

    if (current_fw) {
        rlp_semver_t cur_v;
        if (!rlp_semver_parse(current_fw->version, &cur_v)) return RLP_MAN_ERR_BAD_VERSION;
        if (m->min_fw_version[0] != '\0') {
            rlp_semver_t req_v;
            if (!rlp_semver_parse(m->min_fw_version, &req_v)) return RLP_MAN_ERR_DEPENDENCY_FW;
            if (rlp_semver_compare(&cur_v, &req_v) < 0) return RLP_MAN_ERR_DEPENDENCY_FW;
        }
        if (rlp_semver_compare(&cand_v, &cur_v) < 0) return RLP_MAN_ERR_DOWNGRADE;
        if (rlp_semver_compare(&cand_v, &cur_v) == 0 && m->build_number < current_fw->build_number) {
            return RLP_MAN_ERR_DOWNGRADE;
        }
    }
    return RLP_MAN_OK;
}

bool rlp_manifest_digest_matches(const rlp_manifest_t *m, const uint8_t digest[32]) {
    if (!m || !digest || !is_valid_sha256_hex(m->sha256)) return false;
    static const char kHex[] = "0123456789abcdef";
    char got[65];
    for (int i = 0; i < 32; ++i) {
        got[i * 2]     = kHex[(digest[i] >> 4) & 0x0F];
        got[i * 2 + 1] = kHex[digest[i] & 0x0F];
    }
    got[64] = '\0';
    for (int i = 0; i < 64; ++i) {
        if (tolower((unsigned char)m->sha256[i]) != got[i]) return false;
    }
    return true;
}

const char *rlp_manifest_result_str(rlp_manifest_result_t r) {
    switch (r) {
        case RLP_MAN_OK:                 return "OK";
        case RLP_MAN_ERR_PARSE:          return "BAD_JSON";
        case RLP_MAN_ERR_MISSING_FIELD:  return "MISSING_FIELD";
        case RLP_MAN_ERR_BAD_VERSION:    return "BAD_VERSION";
        case RLP_MAN_ERR_BOARD_MISMATCH: return "BOARD_MISMATCH";
        case RLP_MAN_ERR_HW_REV:         return "HW_REV_MISMATCH";
        case RLP_MAN_ERR_BOOTLOADER_OLD: return "BOOTLOADER_OLD";
        case RLP_MAN_ERR_DEPENDENCY_FW:  return "DEP_FW_OLD";
        case RLP_MAN_ERR_DOWNGRADE:      return "DOWNGRADE";
        case RLP_MAN_ERR_CHANNEL:        return "CHANNEL_MISMATCH";
        case RLP_MAN_ERR_BAD_SHA256:     return "BAD_SHA256";
        case RLP_MAN_ERR_SIZE_OVERFLOW:  return "TOO_LARGE";
        default:                         return "UNKNOWN";
    }
}
