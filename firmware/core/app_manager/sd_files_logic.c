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
    for (; name[len] != '\0'; ++len) {
        unsigned char c = (unsigned char)name[len];
        if (c == '/' || bad_char(c)) return false;
        if (len >= RLP_FML_NAME_MAX) return false;
    }
    return len > 0U;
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
