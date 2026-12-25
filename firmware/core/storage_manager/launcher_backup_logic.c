#include "storage_manager/launcher_backup_logic.h"

#include <stdio.h>
#include <string.h>

#define BKP_PREFIX "launcher-"
#define BKP_PREFIX_LEN 9U
#define BKP_SUFFIX ".bin"
#define BKP_SUFFIX_LEN 4U
#define BKP_ENC_HDR_LEN 8U

static bool is_safe_ver_char(char c) {
    return (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') ||
           c == '.' || c == '_' || c == '-';
}

static bool is_digit(char c) {
    return (c >= '0' && c <= '9');
}

static void write_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint32_t read_le32(const uint8_t *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static bool hash_is_nonzero(const uint8_t sha[RLP_BKP_SHA256_LEN]) {
    uint8_t acc = 0U;
    for (size_t i = 0U; i < RLP_BKP_SHA256_LEN; ++i) {
        acc |= sha[i];
    }
    return acc != 0U;
}

bool rlp_layout_is_home(uint32_t ota0_size, uint32_t ota1_size) {
    return ota0_size > 0U && ota1_size > 0U && ota0_size != ota1_size;
}

rlp_move_home_decision_t rlp_move_home_decide(bool is_home_layout,
                                              uint8_t running_slot,
                                              bool pending_verify,
                                              uint32_t attempts,
                                              uint32_t image_len,
                                              uint32_t home_size) {
    if (!is_home_layout || running_slot != 1U) {
        return RLP_MOVE_HOME_NO;
    }
    if (pending_verify) {
        return RLP_MOVE_HOME_WAIT_HEALTHY;
    }
    if (image_len == 0U || home_size == 0U || image_len > home_size) {
        return RLP_MOVE_HOME_TOO_BIG;
    }
    if (attempts >= RLP_BKP_MAX_ATTEMPTS) {
        return RLP_MOVE_HOME_MAX_ATTEMPTS;
    }
    return RLP_MOVE_HOME_DO_MOVE;
}

const char *rlp_move_home_decision_str(rlp_move_home_decision_t decision) {
    switch (decision) {
        case RLP_MOVE_HOME_NO:           return "No move needed";
        case RLP_MOVE_HOME_WAIT_HEALTHY: return "Waiting for health check";
        case RLP_MOVE_HOME_DO_MOVE:      return "Move home";
        case RLP_MOVE_HOME_TOO_BIG:      return "Image larger than home slot";
        case RLP_MOVE_HOME_MAX_ATTEMPTS: return "Max move attempts reached";
        default:                         return "Unknown";
    }
}

bool rlp_bkp_build_filename(const char *version,
                            uint32_t build_num,
                            char *out,
                            size_t out_sz) {
    if (!version || version[0] == '\0' || !out || out_sz == 0U) {
        return false;
    }

    char ver_san[RLP_BKP_NAME_MAX + 1U];
    size_t vlen = 0U;
    for (; version[vlen] != '\0'; ++vlen) {
        if (vlen >= RLP_BKP_NAME_MAX) {
            return false;
        }
        char c = version[vlen];
        ver_san[vlen] = is_safe_ver_char(c) ? c : '_';
    }
    ver_san[vlen] = '\0';

    /* Prevent ".." inside the version segment from failing exact matching. */
    for (size_t i = 0U; i + 1U < vlen; ++i) {
        if (ver_san[i] == '.' && ver_san[i + 1U] == '.') {
            ver_san[i] = '_';
            ver_san[i + 1U] = '_';
        }
    }

    char tmp[RLP_BKP_NAME_MAX + 32U];
    int n = snprintf(tmp, sizeof(tmp), BKP_PREFIX "%s-b%lu" BKP_SUFFIX,
                     ver_san, (unsigned long)build_num);
    if (n <= 0 || (size_t)n > RLP_BKP_NAME_MAX || (size_t)n >= out_sz) {
        return false;
    }
    memcpy(out, tmp, (size_t)n + 1U);
    return rlp_bkp_name_matches(out);
}

bool rlp_bkp_build_filename_nth(const char *version, uint32_t build_num, unsigned nth, char *out, size_t out_sz) {
    if (nth <= 1U) return rlp_bkp_build_filename(version, build_num, out, out_sz);
    char v[RLP_BKP_NAME_MAX + 1U];
    const int n = version && version[0] ? snprintf(v, sizeof(v), "%s-%u", version, nth) : -1;
    return n > 0 && (size_t)n < sizeof(v) && rlp_bkp_build_filename(v, build_num, out, out_sz);
}

bool rlp_bkp_parse_filename(const char *name,
                            char *out_ver,
                            size_t ver_sz,
                            uint32_t *out_build) {
    if (!name) return false;
    size_t len = strlen(name);
    if (len > RLP_BKP_NAME_MAX || len < BKP_PREFIX_LEN + 1U + 3U + BKP_SUFFIX_LEN) {
        return false;
    }
    if (strncmp(name, BKP_PREFIX, BKP_PREFIX_LEN) != 0) {
        return false;
    }
    if (strcmp(name + len - BKP_SUFFIX_LEN, BKP_SUFFIX) != 0) {
        return false;
    }

    size_t body_end = len - BKP_SUFFIX_LEN;
    size_t pos = body_end;
    while (pos > BKP_PREFIX_LEN && is_digit(name[pos - 1U])) {
        pos--;
    }
    /* Must have at least one digit, preceded by "-b". */
    if (pos == body_end || pos < BKP_PREFIX_LEN + 3U) {
        return false;
    }
    if (name[pos - 2U] != '-' || name[pos - 1U] != 'b') {
        return false;
    }

    size_t ver_start = BKP_PREFIX_LEN;
    size_t ver_end = pos - 2U;
    if (ver_end <= ver_start) {
        return false;
    }

    for (size_t i = ver_start; i < ver_end; ++i) {
        if (!is_safe_ver_char(name[i])) {
            return false;
        }
        if (i + 1U < ver_end && name[i] == '.' && name[i + 1U] == '.') {
            return false;
        }
    }

    uint64_t build_val = 0U;
    for (size_t i = pos; i < body_end; ++i) {
        build_val = build_val * 10U + (uint64_t)(name[i] - '0');
        if (build_val > UINT32_MAX) {
            return false;
        }
    }

    if (out_ver && ver_sz > 0U) {
        size_t vlen = ver_end - ver_start;
        if (vlen >= ver_sz) {
            return false;
        }
        memcpy(out_ver, name + ver_start, vlen);
        out_ver[vlen] = '\0';
    }
    if (out_build) {
        *out_build = (uint32_t)build_val;
    }
    return true;
}

bool rlp_bkp_name_matches(const char *name) {
    return rlp_bkp_parse_filename(name, NULL, 0U, NULL);
}

void rlp_bkp_store_upsert(rlp_bkp_store_t *store, const rlp_bkp_record_t *rec) {
    if (!store || !rec || rec->size_bytes == 0U || !rlp_bkp_name_matches(rec->name)) {
        return;
    }
    rlp_bkp_store_t next;
    memset(&next, 0, sizeof(next));
    next.entries[0] = *rec;
    next.count = 1U;

    for (uint8_t i = 0U; i < store->count && i < RLP_BKP_MAX_KEEP; ++i) {
        if (next.count >= RLP_BKP_MAX_KEEP) break;
        if (strcmp(store->entries[i].name, rec->name) == 0) continue;
        next.entries[next.count++] = store->entries[i];
    }
    *store = next;
}

int rlp_bkp_store_find_sha(const rlp_bkp_store_t *store,
                           const uint8_t sha256[RLP_BKP_SHA256_LEN]) {
    if (!store || !sha256 || !hash_is_nonzero(sha256)) {
        return -1;
    }
    for (uint8_t i = 0U; i < store->count && i < RLP_BKP_MAX_KEEP; ++i) {
        if (memcmp(store->entries[i].sha256, sha256, RLP_BKP_SHA256_LEN) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int rlp_bkp_store_find_name(const rlp_bkp_store_t *store, const char *name) {
    if (!store || !name || name[0] == '\0') {
        return -1;
    }
    for (uint8_t i = 0U; i < store->count && i < RLP_BKP_MAX_KEEP; ++i) {
        if (strcmp(store->entries[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

size_t rlp_bkp_store_encode(const rlp_bkp_store_t *store,
                            uint8_t *out,
                            size_t out_cap) {
    if (!store || !out || out_cap < BKP_ENC_HDR_LEN) {
        return 0U;
    }
    if (store->count > RLP_BKP_MAX_KEEP) {
        return 0U;
    }

    size_t pos = BKP_ENC_HDR_LEN;
    write_le32(out, RLP_BKP_RECORD_MAGIC);
    out[4] = RLP_BKP_RECORD_VERSION;
    out[5] = store->count;
    out[6] = 0U;
    out[7] = 0U;

    for (uint8_t i = 0U; i < store->count; ++i) {
        const rlp_bkp_record_t *rec = &store->entries[i];
        size_t nlen = strlen(rec->name);
        if (nlen == 0U || nlen > RLP_BKP_NAME_MAX ||
            rec->size_bytes == 0U || !rlp_bkp_name_matches(rec->name)) {
            return 0U;
        }
        size_t need = 1U + 4U + RLP_BKP_SHA256_LEN + nlen;
        if (pos > out_cap || need > out_cap - pos) {
            return 0U;
        }
        out[pos++] = (uint8_t)nlen;
        write_le32(out + pos, rec->size_bytes);
        pos += 4U;
        memcpy(out + pos, rec->sha256, RLP_BKP_SHA256_LEN);
        pos += RLP_BKP_SHA256_LEN;
        memcpy(out + pos, rec->name, nlen);
        pos += nlen;
    }
    return pos;
}

bool rlp_bkp_store_decode(const uint8_t *in,
                          size_t in_len,
                          rlp_bkp_store_t *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!in || in_len < BKP_ENC_HDR_LEN) {
        return false;
    }
    if (read_le32(in) != RLP_BKP_RECORD_MAGIC) {
        return false;
    }
    if (in[4] != RLP_BKP_RECORD_VERSION || in[5] > RLP_BKP_MAX_KEEP ||
        in[6] != 0U || in[7] != 0U) {
        return false;
    }

    uint8_t count = in[5];
    size_t pos = BKP_ENC_HDR_LEN;
    for (uint8_t i = 0U; i < count; ++i) {
        if (in_len - pos < 1U + 4U + RLP_BKP_SHA256_LEN) {
            memset(out, 0, sizeof(*out));
            return false;
        }
        uint8_t nlen = in[pos++];
        if (nlen == 0U || nlen > RLP_BKP_NAME_MAX) {
            memset(out, 0, sizeof(*out));
            return false;
        }
        uint32_t sz = read_le32(in + pos);
        pos += 4U;
        if (sz == 0U) {
            memset(out, 0, sizeof(*out));
            return false;
        }
        if (in_len - pos < RLP_BKP_SHA256_LEN + nlen) {
            memset(out, 0, sizeof(*out));
            return false;
        }
        rlp_bkp_record_t *rec = &out->entries[i];
        rec->size_bytes = sz;
        memcpy(rec->sha256, in + pos, RLP_BKP_SHA256_LEN);
        pos += RLP_BKP_SHA256_LEN;
        memcpy(rec->name, in + pos, nlen);
        rec->name[nlen] = '\0';
        pos += nlen;
        if (!rlp_bkp_name_matches(rec->name)) {
            memset(out, 0, sizeof(*out));
            return false;
        }
    }

    if (pos != in_len) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    out->count = count;
    return true;
}
