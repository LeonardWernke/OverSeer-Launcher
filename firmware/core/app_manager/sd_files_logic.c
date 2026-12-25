#include "app_manager/sd_files_logic.h"

#include <string.h>

static char to_lower_ascii(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static bool bad_char(unsigned char c) {
    return c < 0x20U || c == 0x7FU || c == '\\' || c == ':' ||
           c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|';
}

bool rlp_fml_path_ok(const char *path) {
    if (!path) return false;
    if (strncmp(path, "/sdcard", 7) != 0) return false;
    if (path[7] != '\0' && path[7] != '/') return false;

    size_t len = strlen(path);
    if (len > RLP_FML_PATH_MAX) return false;
    if (path[7] == '\0') return true;
    if (path[len - 1U] == '/') return false;
    if (strstr(path, "..") != NULL) return false;

    size_t seg_start = 8U;
    for (size_t i = 7U; i <= len; ++i) {
        unsigned char c = (unsigned char)path[i];
        if (c == '/' || c == '\0') {
            if (i > 7U) {
                size_t seg_len = i - seg_start;
                if (seg_len == 0U || seg_len > RLP_FML_NAME_MAX) return false;
                if (seg_len == 1U && path[seg_start] == '.') return false;
            }
            seg_start = i + 1U;
        } else if (bad_char(c)) {
            return false;
        }
    }
    return true;
}

bool rlp_fml_name_ok(const char *name) {
    if (!name || name[0] == '\0') return false;
    if (strcmp(name, ".") == 0 || strstr(name, "..") != NULL) return false;
    size_t len = 0U;
    bool blank = true; /* Only 0xFF: not a file, but a card whose formatting was cut off */
    for (; name[len] != '\0'; ++len) {
        unsigned char c = (unsigned char)name[len];
        if (c == '/' || bad_char(c)) return false;
        if (len >= RLP_FML_NAME_MAX) return false;
        if (c != 0xFFU && c != '.') blank = false;
    }
    return !blank;
}

bool rlp_fml_is_bin(const char *name) {
    if (!name) return false;
    size_t len = strlen(name);
    if (len < 5U) return false;
    return name[len - 4U] == '.' &&
           to_lower_ascii(name[len - 3U]) == 'b' &&
           to_lower_ascii(name[len - 2U]) == 'i' &&
           to_lower_ascii(name[len - 1U]) == 'n';
}

bool rlp_fml_is_inside(const char *parent, const char *child) {
    if (!rlp_fml_path_ok(parent) || !rlp_fml_path_ok(child)) return false;
    size_t plen = strlen(parent);
    if (strcmp(parent, child) == 0) return true;
    if (strncmp(parent, child, plen) == 0 && child[plen] == '/') return true;
    return false;
}

bool rlp_fml_join(const char *dir, const char *name, char *out, size_t cap) {
    if (!out || cap == 0U) return false;
    out[0] = '\0';
    if (!rlp_fml_path_ok(dir) || !rlp_fml_name_ok(name)) return false;
    size_t dlen = strlen(dir);
    size_t nlen = strlen(name);
    if (dlen + 1U + nlen + 1U > cap) return false;
    memcpy(out, dir, dlen);
    out[dlen] = '/';
    memcpy(out + dlen + 1U, name, nlen + 1U);
    if (!rlp_fml_path_ok(out)) {
        out[0] = '\0';
        return false;
    }
    return true;
}

bool rlp_fml_parent(const char *path, char *out, size_t cap) {
    if (!out || cap == 0U) return false;
    out[0] = '\0';
    if (!rlp_fml_path_ok(path) || strcmp(path, "/sdcard") == 0) return false;
    const char *slash = strrchr(path, '/');
    if (!slash || slash <= path) return false;
    size_t len = (size_t)(slash - path);
    if (len + 1U > cap) return false;
    memcpy(out, path, len);
    out[len] = '\0';
    return rlp_fml_path_ok(out);
}

const char *rlp_fml_basename(const char *path) {
    if (!path) return "";
    const char *slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

bool rlp_fml_safe_fw_name(const char *in, char *out, size_t cap) {
    if (!out || cap < 6U) return false;
    size_t max_base = cap - 5U; /* room for ".bin\0" */
    if (max_base > 59U) max_base = 59U; /* fit RLP_INST_NAME_MAX (63) */

    size_t w = 0U;
    if (in) {
        size_t len = strlen(in);
        if (len >= 4U && rlp_fml_is_bin(in)) len -= 4U;
        for (size_t i = 0U; i < len && w < max_base; ++i) {
            unsigned char c = (unsigned char)in[i];
            bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
            if (ok) {
                if (w == 0U && c == '.') continue;
                if (c == '.' && w > 0U && out[w - 1U] == '.') continue;
                out[w++] = (char)c;
            } else if (c == ' ' || c == '/') {
                if (w > 0U && out[w - 1U] != '_') out[w++] = '_';
            }
        }
    }
    while (w > 0U && (out[w - 1U] == '.' || out[w - 1U] == '_')) w--;
    if (w == 0U) {
        memcpy(out, "app", 3U);
        w = 3U;
    }
    memcpy(out + w, ".bin", 5U);
    return true;
}

int rlp_fml_cmp_entries(bool a_dir, const char *a_name, bool b_dir, const char *b_name) {
    if (a_dir != b_dir) return a_dir ? -1 : 1;
    if (!a_name) a_name = "";
    if (!b_name) b_name = "";
    for (size_t i = 0U; ; ++i) {
        unsigned char ca = (unsigned char)to_lower_ascii(a_name[i]);
        unsigned char cb = (unsigned char)to_lower_ascii(b_name[i]);
        if (ca != cb) return (int)ca - (int)cb;
        if (ca == '\0') return 0;
    }
}

static bool has_nonzero_32(const uint8_t *p) {
    if (!p) return false;
    uint8_t acc = 0U;
    for (size_t i = 0U; i < 32U; ++i) acc |= p[i];
    return acc != 0U;
}

static bool is_hex_char(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool src_text_ok(const char *s, size_t len, size_t max_len) {
    if (len > max_len) return false;
    for (size_t i = 0U; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20U || c == 0x7FU) return false;
    }
    return true;
}

static bool src_app_ok(const char *s, size_t len) {
    if (len == 0U) return true;
    if (len != RLP_FML_SRC_APP_LEN) return false;
    for (size_t i = 0U; i < len; ++i) {
        if (!is_hex_char(s[i])) return false;
    }
    return true;
}

bool rlp_fml_src_app_hex(const uint8_t elf_sha[32], const uint8_t img_sha[32], char out[17]) {
    static const char kHex[] = "0123456789abcdef";
    if (!out) return false;
    out[0] = '\0';
    const uint8_t *pick = has_nonzero_32(elf_sha) ? elf_sha
                        : has_nonzero_32(img_sha) ? img_sha
                        : NULL;
    if (!pick) return false;
    for (size_t i = 0U; i < 8U; ++i) {
        out[i * 2U] = kHex[(pick[i] >> 4) & 0x0FU];
        out[i * 2U + 1U] = kHex[pick[i] & 0x0FU];
    }
    out[RLP_FML_SRC_APP_LEN] = '\0';
    return true;
}

static bool src_append_kv(char *out, size_t cap, size_t *pos, const char *key, const char *val, size_t max_len) {
    if (!val || val[0] == '\0') return true;
    size_t vlen = strlen(val);
    if (!src_text_ok(val, vlen, max_len)) return true;
    size_t klen = strlen(key);
    if (*pos + klen + 1U + vlen + 2U > cap) return false;
    memcpy(out + *pos, key, klen);
    *pos += klen;
    out[(*pos)++] = '=';
    memcpy(out + *pos, val, vlen);
    *pos += vlen;
    out[(*pos)++] = '\n';
    out[*pos] = '\0';
    return true;
}

size_t rlp_fml_src_format(const rlp_fml_src_t *src, char *out, size_t cap) {
    if (!src || !out || cap == 0U) return 0U;
    out[0] = '\0';
    size_t pos = 0U;
    if (!src_append_kv(out, cap, &pos, "name", src->name, RLP_FML_SRC_NAME_MAX)) return 0U;
    if (!src_append_kv(out, cap, &pos, "fid", src->fid, RLP_FML_SRC_FID_MAX)) return 0U;
    if (!src_append_kv(out, cap, &pos, "version", src->version, RLP_FML_SRC_VER_MAX)) return 0U;
    if (!src_append_kv(out, cap, &pos, "date", src->date, RLP_FML_SRC_DATE_MAX)) return 0U;
    if (src->app[0] != '\0' && src_app_ok(src->app, strlen(src->app))) {
        char app_lc[RLP_FML_SRC_APP_LEN + 1U];
        for (size_t i = 0U; i < RLP_FML_SRC_APP_LEN; ++i) app_lc[i] = to_lower_ascii(src->app[i]);
        app_lc[RLP_FML_SRC_APP_LEN] = '\0';
        if (!src_append_kv(out, cap, &pos, "app", app_lc, RLP_FML_SRC_APP_LEN)) return 0U;
    }
    return pos;
}

static bool src_copy_field(char *dst, size_t max_len, const char *val, size_t vlen) {
    if (vlen > max_len) return false;
    memcpy(dst, val, vlen);
    dst[vlen] = '\0';
    return true;
}

bool rlp_fml_src_parse(const char *text, size_t len, rlp_fml_src_t *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!text || len == 0U || len > RLP_FML_SRC_FILE_MAX) return false;

    size_t i = 0U;
    while (i < len) {
        size_t start = i;
        while (i < len && text[i] != '\n') i++;
        size_t end = i;
        if (i < len && text[i] == '\n') i++;
        if (end > start && text[end - 1U] == '\r') end--;

        size_t llen = end - start;
        if (llen == 0U) continue;
        const char *line = text + start;
        if (!src_text_ok(line, llen, RLP_FML_SRC_FILE_MAX)) return false;

        const char *eq = memchr(line, '=', llen);
        if (!eq || eq == line) return false;
        size_t klen = (size_t)(eq - line);
        const char *val = eq + 1;
        size_t vlen = llen - klen - 1U;

        if (klen == 4U && memcmp(line, "name", 4U) == 0) {
            if (!src_copy_field(out->name, RLP_FML_SRC_NAME_MAX, val, vlen)) return false;
        } else if (klen == 3U && memcmp(line, "fid", 3U) == 0) {
            if (!src_copy_field(out->fid, RLP_FML_SRC_FID_MAX, val, vlen)) return false;
        } else if (klen == 7U && memcmp(line, "version", 7U) == 0) {
            if (!src_copy_field(out->version, RLP_FML_SRC_VER_MAX, val, vlen)) return false;
        } else if (klen == 4U && memcmp(line, "date", 4U) == 0) {
            if (!src_copy_field(out->date, RLP_FML_SRC_DATE_MAX, val, vlen)) return false;
        } else if (klen == 3U && memcmp(line, "app", 3U) == 0) {
            if (!src_app_ok(val, vlen)) return false;
            for (size_t k = 0U; k < vlen; ++k) out->app[k] = to_lower_ascii(val[k]);
            out->app[vlen] = '\0';
        }
    }
    return true;
}
