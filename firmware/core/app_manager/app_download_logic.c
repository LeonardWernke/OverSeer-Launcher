#include "app_manager/app_download_logic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FW_DIR "/sdcard/firmware/"

void rlp_dll_clean(char *s) {
    for (; *s; ++s) if ((unsigned char)*s < 0x20U || *s == 0x7F) *s = ' ';
}

static bool clean(const char *s) {
    for (; *s; ++s) if ((unsigned char)*s < 0x20U || *s == 0x7F) return false;
    return true;
}

size_t rlp_dll_split(char *line, char **out, size_t max) {
    size_t len = strlen(line);
    while (len > 0U && (line[len - 1U] == '\n' || line[len - 1U] == '\r')) line[--len] = '\0';
    size_t n = 0;
    for (char *p = line; n < max;) {
        out[n++] = p;
        p = strchr(p, '\t');
        if (!p) return n;
        *p++ = '\0';
    }
    return max + 1U; /* Too many */
}

/* Between spaces, so a part of an ending does not match */
static const char kTypes[] =
    " bin uf2 elf hex img fat spiffs littlefs csv json txt md ini cfg conf yaml yml xml log"
    " html htm css js py mpy lua be wasm bas ino c h cpp hpp"
    " vlw bdf ttf otf fnt fon bmp jpg jpeg png gif svg ico raw rgb565"
    " mp3 wav ogg flac aac mid mod rtttl ir sub nfc rfid pem crt cer sig zip gz tar gcode pdf ";

bool rlp_dll_file_ok(const char *name) {
    const size_t len = strlen(name);
    const char *dot = strrchr(name, '.');
    if (len > RLP_DLL_FILE_MAX || !dot || dot == name || name[0] == '.' || name[0] == ' ' || !clean(name) ||
        strpbrk(name, "/\\:*?\"<>|")) return false;
    char want[12];
    const size_t n = strlen(dot + 1);
    if (n == 0U || n > sizeof(want) - 3U) return false;
    want[0] = ' ';
    for (size_t i = 0; i < n; ++i) {
        const char c = dot[1U + i];
        if (c == ' ') return false;
        want[1U + i] = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
    }
    want[n + 1U] = ' ';
    want[n + 2U] = '\0';
    return strstr(kTypes, want) != NULL;
}

static bool dst_ok(const char *dst) {
    static const char kFiles[] = RLP_DLL_FILES_DIR "/";
    if (strncmp(dst, kFiles, sizeof(kFiles) - 1U) == 0) return rlp_dll_file_ok(dst + sizeof(kFiles) - 1U);
    const size_t dir = sizeof(FW_DIR) - 1U, len = strlen(dst);
    if (len < dir + 5U || strncmp(dst, FW_DIR, dir) != 0 || strcmp(dst + len - 4U, ".bin") != 0) return false;
    return !strpbrk(dst + dir, "/\\:*?\"<>|") && !strstr(dst, "..");
}

static bool entry_ok(const rlp_dll_entry_t *e) {
    return strncmp(e->url, "https://", 8) == 0 && !strchr(e->url, ' ') && e->name[0] != '\0' && dst_ok(e->dst) &&
           clean(e->url) && clean(e->name) && clean(e->fid) && clean(e->version) && clean(e->date) &&
           clean(e->dst) && clean(e->etag);
}

size_t rlp_dll_format(const rlp_dll_entry_t *e, char *out, size_t cap) {
    if (!entry_ok(e)) return 0;
    const int n = snprintf(out, cap, "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%lu\t%d\n", e->url, e->name, e->fid, e->version,
                           e->date, e->dst, e->etag, (unsigned long)e->total, e->failed ? 1 : 0);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0U;
}

static bool take(char *dst, size_t cap, const char *src) {
    const size_t len = strlen(src);
    if (len >= cap) return false;
    memcpy(dst, src, len + 1U);
    return true;
}

bool rlp_dll_parse(char *line, rlp_dll_entry_t *out) {
    char *f[9];
    memset(out, 0, sizeof(*out));
    if (rlp_dll_split(line, f, 9) != 9U) return false;
    if (!take(out->url, sizeof(out->url), f[0]) || !take(out->name, sizeof(out->name), f[1]) ||
        !take(out->fid, sizeof(out->fid), f[2]) || !take(out->version, sizeof(out->version), f[3]) ||
        !take(out->date, sizeof(out->date), f[4]) || !take(out->dst, sizeof(out->dst), f[5]) ||
        !take(out->etag, sizeof(out->etag), f[6])) return false;
    char *end = NULL;
    const unsigned long total = strtoul(f[7], &end, 10);
    if (end == f[7] || *end != '\0' || f[7][0] == '-' || total > UINT32_MAX) return false;
    if (strcmp(f[8], "0") != 0 && strcmp(f[8], "1") != 0) return false;
    out->total = (uint32_t)total;
    out->failed = f[8][0] == '1';
    return entry_ok(out);
}

uint32_t rlp_dll_resume_at(const rlp_dll_entry_t *e, uint32_t have) {
    /* Without a mark from the server nobody can tell whether the file has changed. */
    if (e->etag[0] == '\0' || e->total == 0U || have > e->total) return 0;
    have &= ~4095U;
    return have < e->total ? have : 0U;
}
