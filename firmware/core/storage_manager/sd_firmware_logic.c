#include "storage_manager/sd_firmware_logic.h"

#include <string.h>

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_le32(const uint8_t *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static char ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static bool has_bin_ext_ci(const char *name, size_t len) {
    if (len < 5U) return false;
    const char *ext = name + len - 4U;
    return ext[0] == '.' &&
           ascii_lower(ext[1]) == 'b' &&
           ascii_lower(ext[2]) == 'i' &&
           ascii_lower(ext[3]) == 'n';
}

static void copy_untrusted_cstr(char *dst, size_t dst_size, const uint8_t *src, size_t src_len) {
    if (!dst || dst_size == 0U) return;
    size_t max_copy = dst_size - 1U;
    if (src_len < max_copy) max_copy = src_len;
    size_t i = 0U;
    while (i < max_copy && src[i] != '\0') {
        dst[i] = (char)src[i];
        i++;
    }
    dst[i] = '\0';
}

rlp_sd_name_result_t rlp_sd_fw_check_name(const char *name) {
    if (!name || name[0] == '\0' || name[0] == '.') {
        return RLP_SD_NAME_IGNORE;
    }

    size_t len = 0U;
    while (name[len] != '\0') {
        unsigned char ch = (unsigned char)name[len];
        if (ch < 0x20U || ch == 0x7FU || ch == '/' || ch == '\\') {
            return RLP_SD_NAME_IGNORE;
        }
        len++;
    }

    if (!has_bin_ext_ci(name, len)) {
        return RLP_SD_NAME_IGNORE;
    }

    if (len > RLP_SD_FW_NAME_MAX) {
        return RLP_SD_NAME_TOO_LONG;
    }

    return RLP_SD_NAME_OK;
}

bool rlp_sd_fw_upload_name_ok(const char *name) {
    char base[RLP_SD_FW_NAME_MAX + 5U];
    if (!name) return false;
    size_t len = 0U;
    for (; name[len] != '\0'; ++len) {
        char c = name[len];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == '-' || c == '_';
        if (!ok || len + 1U >= sizeof(base)) return false;
        base[len] = c;
    }
    base[len] = '\0';
    if (len > 4U && strcmp(base + len - 4U, ".sig") == 0) base[len - 4U] = '\0';
    return rlp_sd_fw_check_name(base) == RLP_SD_NAME_OK;
}

bool rlp_sd_fw_parse_header(const uint8_t *buf, size_t len, rlp_sd_fw_header_t *out) {
    if (!buf || !out) return false;
    memset(out, 0, sizeof(*out));

    if (len < RLP_SD_FW_HEADER_MIN_LEN) return false;
    if (buf[0] != RLP_SD_FW_IMG_MAGIC) return false;
    if (read_le16(buf + 12U) != RLP_SD_FW_CHIP_ESP32) return false;

    const uint8_t *desc = buf + RLP_SD_FW_APP_DESC_OFFSET;
    if (read_le32(desc) != RLP_SD_FW_APP_DESC_MAGIC) return false;

    /* App descriptor offsets: version at +16 (32 B), project_name at +48 (32 B). */
    copy_untrusted_cstr(out->app_version, sizeof(out->app_version), desc + 16U, 32U);
    copy_untrusted_cstr(out->app_name, sizeof(out->app_name), desc + 48U, 32U);
    out->valid = true;
    return true;
}

bool rlp_sd_fw_same_build(const uint8_t a[RLP_SD_FW_SHA256_LEN],
                          const uint8_t b[RLP_SD_FW_SHA256_LEN]) {
    if (!a || !b) return false;
    uint8_t or_a = 0U;
    uint8_t or_b = 0U;
    for (size_t i = 0U; i < RLP_SD_FW_SHA256_LEN; ++i) {
        or_a |= a[i];
        or_b |= b[i];
    }
    if (or_a == 0U || or_b == 0U) return false;
    return memcmp(a, b, RLP_SD_FW_SHA256_LEN) == 0;
}

static bool has_non_ff(const uint8_t *buf, size_t len) {
    for (size_t i = 0U; i < len; ++i) {
        if (buf[i] != 0xFFU) return true;
    }
    return false;
}

static rlp_sd_fw_locate_err_t measure_image_len(rlp_sd_fw_read_fn read_fn,
                                                void *ctx,
                                                uint32_t app_off,
                                                uint32_t max_len,
                                                const uint8_t first_hdr[RLP_SD_FW_HEADER_MIN_LEN],
                                                uint32_t *out_len) {
    uint8_t seg_count = first_hdr[1];
    uint8_t hash_appended = first_hdr[23];
    if (seg_count == 0U || seg_count > 16U) return RLP_SD_LOC_DAMAGED;
    if (hash_appended != 0U && hash_appended != 1U) return RLP_SD_LOC_DAMAGED;

    uint32_t img_len = 24U;
    for (uint8_t s = 0U; s < seg_count; ++s) {
        if (img_len > max_len) return RLP_SD_LOC_DAMAGED;
        uint32_t avail = max_len - img_len;
        if (avail < 8U) return RLP_SD_LOC_DAMAGED;

        uint8_t shdr[8];
        if (s == 0U) {
            memcpy(shdr, first_hdr + 24U, 8U);
        } else {
            if (!read_fn(ctx, app_off + img_len, shdr, 8U)) return RLP_SD_LOC_DAMAGED;
        }
        uint32_t seg_len = read_le32(shdr + 4U);
        img_len += 8U;
        avail -= 8U;
        if (seg_len > avail) return RLP_SD_LOC_DAMAGED;
        img_len += seg_len;
    }

    /* One checksum byte, padded so the image length before the optional SHA-256 is a multiple of 16. */
    if (img_len > max_len) return RLP_SD_LOC_DAMAGED;
    uint32_t avail = max_len - img_len;
    if (avail < 1U) return RLP_SD_LOC_DAMAGED;
    uint32_t rem = (img_len + 1U) % 16U;
    uint32_t pad = rem ? (16U - rem) : 0U;
    uint32_t tail = 1U + pad;
    if (tail > avail) return RLP_SD_LOC_DAMAGED;
    img_len += tail;
    avail -= tail;

    if (hash_appended == 1U) {
        if (RLP_SD_FW_SHA256_LEN > avail) return RLP_SD_LOC_DAMAGED;
        img_len += RLP_SD_FW_SHA256_LEN;
    }
    if (img_len < RLP_SD_FW_HEADER_MIN_LEN) return RLP_SD_LOC_DAMAGED;

    *out_len = img_len;
    return RLP_SD_LOC_OK;
}

rlp_sd_fw_locate_err_t rlp_sd_fw_locate_app(rlp_sd_fw_read_fn read_fn,
                                            void *ctx,
                                            uint32_t file_size,
                                            rlp_sd_fw_app_info_t *out) {
    if (!out) return RLP_SD_LOC_NOT_APP;
    memset(out, 0, sizeof(*out));
    if (!read_fn || file_size < RLP_SD_FW_HEADER_MIN_LEN) return RLP_SD_LOC_NOT_APP;

    uint8_t hdr[RLP_SD_FW_HEADER_MIN_LEN];
    if (!read_fn(ctx, 0U, hdr, sizeof(hdr))) return RLP_SD_LOC_DAMAGED;

    rlp_sd_fw_header_t parsed;
    if (rlp_sd_fw_parse_header(hdr, sizeof(hdr), &parsed)) {
        out->kind = RLP_SD_FW_KIND_PLAIN;
        out->app_offset = 0U;
        out->app_size = file_size;
        out->header = parsed;
        memcpy(out->elf_sha256, hdr + RLP_SD_FW_APP_DESC_OFFSET + 144U, RLP_SD_FW_SHA256_LEN);
        out->has_data_fs = false;
        return RLP_SD_LOC_OK;
    }

    if (hdr[0] == RLP_SD_FW_IMG_MAGIC && read_le16(hdr + 12U) != RLP_SD_FW_CHIP_ESP32) {
        return RLP_SD_LOC_WRONG_CHIP;
    }

    if (file_size < RLP_SD_FW_PART_TABLE_OFF + RLP_SD_FW_PART_ENTRY_SIZE) {
        return RLP_SD_LOC_NOT_APP;
    }

    bool have_app = false;
    uint8_t best_prio = 0U;
    uint32_t best_off = 0U;
    uint32_t best_size = 0U;
    bool has_data_fs = false;

    for (uint32_t i = 0U; i < RLP_SD_FW_PART_MAX_ENTRIES; ++i) {
        uint32_t entry_off = RLP_SD_FW_PART_TABLE_OFF + (i * RLP_SD_FW_PART_ENTRY_SIZE);
        if (entry_off > file_size || RLP_SD_FW_PART_ENTRY_SIZE > file_size - entry_off) {
            return RLP_SD_LOC_BAD_TABLE;
        }
        uint8_t ent[RLP_SD_FW_PART_ENTRY_SIZE];
        if (!read_fn(ctx, entry_off, ent, sizeof(ent))) return RLP_SD_LOC_DAMAGED;

        if ((ent[0] == 0xFFU && ent[1] == 0xFFU) ||
            (ent[0] == 0xEBU && ent[1] == 0xEBU)) {
            break;
        }
        if (ent[0] != 0xAAU || ent[1] != 0x50U) {
            return (i == 0U) ? RLP_SD_LOC_NOT_APP : RLP_SD_LOC_BAD_TABLE;
        }

        uint8_t ptype = ent[2];
        uint8_t subtype = ent[3];
        uint32_t poff = read_le32(ent + 4U);
        uint32_t psize = read_le32(ent + 8U);

        if (ptype == 0x00U) {
            uint8_t prio = (subtype == 0x00U) ? 3U : (subtype == 0x10U) ? 2U : 1U;
            if (!have_app || prio > best_prio || (prio == best_prio && poff < best_off)) {
                have_app = true;
                best_prio = prio;
                best_off = poff;
                best_size = psize;
            }
        } else if (!has_data_fs && ptype == 0x01U &&
                   (subtype == 0x81U || subtype == 0x82U || subtype == 0x83U)) {
            if (poff < file_size && psize > 0U) {
                uint32_t check_len = 32U;
                if (file_size - poff < check_len) check_len = file_size - poff;
                if (psize < check_len) check_len = psize;
                uint8_t fs_buf[32];
                if (read_fn(ctx, poff, fs_buf, check_len) && has_non_ff(fs_buf, check_len)) {
                    has_data_fs = true;
                }
            }
        }
    }

    if (!have_app) return RLP_SD_LOC_NO_APP;
    if (best_off > file_size || file_size - best_off < RLP_SD_FW_HEADER_MIN_LEN) {
        return RLP_SD_LOC_DAMAGED;
    }
    if (best_size < RLP_SD_FW_HEADER_MIN_LEN || best_size > UINT32_MAX - best_off) {
        return RLP_SD_LOC_DAMAGED;
    }

    uint32_t file_rem = file_size - best_off;
    uint32_t max_len = (best_size < file_rem) ? best_size : file_rem;
    if (!read_fn(ctx, best_off, hdr, sizeof(hdr))) return RLP_SD_LOC_DAMAGED;

    if (hdr[0] == RLP_SD_FW_IMG_MAGIC && read_le16(hdr + 12U) != RLP_SD_FW_CHIP_ESP32) {
        return RLP_SD_LOC_WRONG_CHIP;
    }
    if (!rlp_sd_fw_parse_header(hdr, sizeof(hdr), &parsed)) {
        return RLP_SD_LOC_DAMAGED;
    }

    uint32_t img_len = 0U;
    rlp_sd_fw_locate_err_t lerr = measure_image_len(read_fn, ctx, best_off, max_len, hdr, &img_len);
    if (lerr != RLP_SD_LOC_OK) return lerr;

    out->kind = RLP_SD_FW_KIND_FULL_FLASH;
    out->app_offset = best_off;
    out->app_size = img_len;
    out->header = parsed;
    memcpy(out->elf_sha256, hdr + RLP_SD_FW_APP_DESC_OFFSET + 144U, RLP_SD_FW_SHA256_LEN);
    out->has_data_fs = has_data_fs;
    return RLP_SD_LOC_OK;
}

const char *rlp_sd_fw_locate_err_str(rlp_sd_fw_locate_err_t err) {
    switch (err) {
        case RLP_SD_LOC_OK:         return "OK";
        case RLP_SD_LOC_NOT_APP:    return "Not an ESP32 app";
        case RLP_SD_LOC_WRONG_CHIP: return "Wrong chip";
        case RLP_SD_LOC_BAD_TABLE:  return "Bad partition table";
        case RLP_SD_LOC_NO_APP:     return "No app in image";
        case RLP_SD_LOC_DAMAGED:    return "Damaged image";
        default:                    return "Unknown error";
    }
}

rlp_sd_install_decision_t rlp_sd_fw_decide_install(bool has_sig,
                                                   rlp_sd_sig_result_t sig_res,
                                                   bool unsigned_allowed) {
    if (!has_sig) {
        return unsigned_allowed ? RLP_SD_ALLOW_UNSIGNED : RLP_SD_DENY_UNSIGNED_DISABLED;
    }

    /* A present .sig must always verify, even when unsigned apps are allowed. */
    switch (sig_res) {
        case RLP_SD_SIG_OK:          return RLP_SD_ALLOW_SIGNED;
        case RLP_SD_SIG_NO_PUBKEY:   return RLP_SD_DENY_NO_PUBKEY;
        case RLP_SD_SIG_REVOKED_KEY: return RLP_SD_DENY_REVOKED_KEY;
        case RLP_SD_SIG_INVALID:     return RLP_SD_DENY_BAD_SIG;
        default:                     return RLP_SD_DENY_SIG_ERROR;
    }
}

bool rlp_sd_fw_decision_allows(rlp_sd_install_decision_t decision) {
    return (decision == RLP_SD_ALLOW_SIGNED || decision == RLP_SD_ALLOW_UNSIGNED);
}

const char *rlp_sd_fw_decision_str(rlp_sd_install_decision_t decision) {
    switch (decision) {
        case RLP_SD_ALLOW_SIGNED:           return "Signed (verified)";
        case RLP_SD_ALLOW_UNSIGNED:         return "Unsigned (allowed)";
        case RLP_SD_DENY_UNSIGNED_DISABLED: return "Unsigned apps disabled";
        case RLP_SD_DENY_BAD_SIG:           return "Bad signature";
        case RLP_SD_DENY_NO_PUBKEY:         return "No trusted key";
        case RLP_SD_DENY_REVOKED_KEY:       return "Signing key revoked";
        default:                            return "Signature check error";
    }
}
