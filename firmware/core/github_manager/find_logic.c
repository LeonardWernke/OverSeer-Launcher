#include "github_manager/find_logic.h"

#include <stdio.h>
#include <string.h>
#include "app_manager/app_download_logic.h"

/* Endings with spaces around them. The page has the same list (web_ui/page/search.js). */
static const struct { const char *name, *ends, *also; } k_kinds[RLP_FIND_KINDS] = {
    [RLP_FIND_ALL]    = { "Everything", NULL, "" },
    [RLP_FIND_APP]    = { "Apps", " bin ", " esp32" },
    [RLP_FIND_PAGE]   = { "Web pages", " html htm css ", " html" },
    [RLP_FIND_RADIO]  = { "Infrared, radio", " ir sub nfc rfid ", " flipper" },
    [RLP_FIND_LOOK]   = { "Pictures, fonts", " vlw bdf ttf otf fnt fon bmp jpg jpeg png gif svg ico raw rgb565 ", "" },
    [RLP_FIND_SOUND]  = { "Sounds", " mp3 wav ogg flac aac mid mod rtttl ", "" },
    [RLP_FIND_SCRIPT] = { "Scripts", " js py mpy lua be wasm bas ", "" },
    [RLP_FIND_TEXT]   = { "Data, text", " csv json txt md ini cfg conf yaml yml xml log pdf gcode ", "" },
    [RLP_FIND_PACK]   = { "Archives", " zip gz tar img fat spiffs littlefs uf2 ", "" },
};

const char *rlp_find_kind_name(rlp_find_kind_t kind) { return k_kinds[kind < RLP_FIND_KINDS ? kind : 0].name; }

static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static bool ends_as(const char *path, const char *ends) {
    const char *slash = strrchr(path, '/'), *dot = strrchr(path, '.');
    if (!dot || dot == path || (slash && dot <= slash + 1)) return false;
    char want[12] = " ";
    size_t n = 1;
    for (const char *p = dot + 1; *p; ++p) {
        if (n > sizeof(want) - 3U || *p == ' ') return false;
        want[n++] = low(*p);
    }
    want[n++] = ' ';
    want[n] = '\0';
    return n > 2U && strstr(ends, want) != NULL;
}

/* Parts of other apps and of the project itself, which nobody wants on the card. */
static bool is_junk(const char *path) {
    static const char *const k_dirs[] = { "node_modules/", "test/", "tests/", "vendor/", "third_party/", "CMakeFiles/" };
    static const char *const k_files[] = { "bootloader", "partition", "boot_app0", "ota_data" };
    if (path[0] == '.' || strstr(path, "/.")) return true;
    for (size_t i = 0; i < sizeof(k_dirs) / sizeof(k_dirs[0]); ++i) {
        const char *at = strstr(path, k_dirs[i]);
        if (at && (at == path || at[-1] == '/')) return true;
    }
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    for (size_t i = 0; i < sizeof(k_files) / sizeof(k_files[0]); ++i) if (strstr(name, k_files[i])) return true;
    return false;
}

bool rlp_find_fits(const char *path, rlp_find_kind_t kind) {
    if (kind >= RLP_FIND_KINDS || is_junk(path)) return false;
    if (kind != RLP_FIND_ALL) return ends_as(path, k_kinds[kind].ends);
    for (int k = RLP_FIND_ALL + 1; k < RLP_FIND_KINDS; ++k) if (k != RLP_FIND_TEXT && ends_as(path, k_kinds[k].ends)) return true;
    return false;
}

/* ---- the reader ---- */

void rlp_find_start(rlp_find_reader_t *r, rlp_find_what_t what, rlp_find_kind_t kind) {
    r->what = what;
    r->kind = kind;
    r->bad = r->more = false;
    r->depth = r->u_left = r->key_len = r->text_len = 0;
    r->objects = r->number = 0;
    r->in_str = r->esc = r->want_key = r->is_key = r->cut = r->blob = r->in_number = false;
    r->key[0] = r->text[0] = r->tag[0] = '\0';
    memset(&r->now, 0, sizeof(r->now));
}

static bool is_object(const rlp_find_reader_t *r) { return r->depth > 0U && (r->objects >> r->depth & 1U); }

/* Level of the objects that are looked for: {items:[{ }]}, [{assets:[{ }]}], {tree:[{ }]} */
static uint8_t item_depth(const rlp_find_reader_t *r) { return r->what == RLP_FIND_READ_RELEASES ? 4U : 3U; }

static void copy(char *to, size_t cap, const char *from) {
    size_t n = strlen(from);
    if (n >= cap) n = cap - 1U;
    memcpy(to, from, n);
    to[n] = '\0';
}

static void take_text(rlp_find_reader_t *r) {
    if (r->what == RLP_FIND_READ_RELEASES && r->depth == 2U && strcmp(r->key, "tag_name") == 0) {
        copy(r->tag, sizeof(r->tag), r->cut || r->text_len >= sizeof(r->tag) ? "" : r->text);
    }
    if (r->depth != item_depth(r)) return;
    if (r->what == RLP_FIND_READ_REPOS) {
        if (strcmp(r->key, "full_name") == 0 && r->text_len < sizeof(r->now.repo.name)) copy(r->now.repo.name, sizeof(r->now.repo.name), r->text);
        else if (strcmp(r->key, "description") == 0) copy(r->now.repo.about, sizeof(r->now.repo.about), r->text);
    } else if (r->what == RLP_FIND_READ_TREE) {
        if (strcmp(r->key, "path") == 0 && !r->cut) copy(r->now.file.path, sizeof(r->now.file.path), r->text);
        else if (strcmp(r->key, "type") == 0) r->blob = strcmp(r->text, "blob") == 0;
    } else if (strcmp(r->key, "name") == 0 && !r->cut && r->tag[0] &&
               strlen(r->tag) + 1U + r->text_len < sizeof(r->now.file.path)) {
        const size_t n = strlen(r->tag);
        memcpy(r->now.file.path, r->tag, n);
        r->now.file.path[n] = '/';
        memcpy(r->now.file.path + n + 1U, r->text, r->text_len + 1U);
    }
}

static void take_number(rlp_find_reader_t *r) {
    if (r->depth != item_depth(r)) return;
    if (r->what == RLP_FIND_READ_REPOS) {
        if (strcmp(r->key, "stargazers_count") == 0) r->now.repo.stars = r->number;
    } else if (strcmp(r->key, "size") == 0) {
        r->now.file.size = r->number;
    }
}

/* False: the list is full. */
static bool take_item(rlp_find_reader_t *r) {
    bool good;
    if (r->what == RLP_FIND_READ_REPOS) {
        good = strchr(r->now.repo.name, '/') != NULL;
    } else {
        char url[RLP_FIND_URL], name[RLP_DLL_FILE_MAX + 1U];
        rlp_find_file_t *f = &r->now.file;
        f->release = r->what == RLP_FIND_READ_RELEASES;
        good = f->path[0] && (f->release || r->blob) && rlp_find_fits(f->path, r->kind) &&
               rlp_find_file_url(r->repo, f, url, sizeof(url)) && rlp_find_card_name(f->path, name, sizeof(name));
    }
    if (good && r->skip > 0U) {
        r->skip--;
    } else if (good) {
        if (r->count >= r->max) {
            r->more = true;
            return false;
        }
        if (r->what == RLP_FIND_READ_REPOS) r->repos[r->count++] = r->now.repo;
        else r->files[r->count++] = r->now.file;
    }
    memset(&r->now, 0, sizeof(r->now));
    r->blob = false;
    return true;
}

static void put(rlp_find_reader_t *r, char c) {
    if (r->is_key) {
        if (r->key_len + 1U < sizeof(r->key)) r->key[r->key_len++] = c;
        else r->cut = true;
    } else if (r->text_len + 1U < sizeof(r->text)) {
        r->text[r->text_len++] = c;
    } else {
        r->cut = true;
    }
}

static void end_text(rlp_find_reader_t *r) {
    r->in_str = false;
    if (r->is_key) {
        r->key[r->cut ? 0 : r->key_len] = '\0';
        r->want_key = false;
        return;
    }
    r->text[r->text_len] = '\0';
    take_text(r);
}

static bool in_text(rlp_find_reader_t *r, char c) {
    if (r->u_left > 0U) { /* \u00e9: the small fonts do not have these */
        if (--r->u_left == 0U) put(r, '?');
    } else if (r->esc) {
        r->esc = false;
        if (c == 'u') r->u_left = 4;
        else put(r, c == 'n' || c == 't' || c == 'r' || c == 'b' || c == 'f' ? ' ' : c);
    } else if (c == '\\') {
        r->esc = true;
    } else if (c == '"') {
        end_text(r);
    } else {
        put(r, (unsigned char)c < 0x20U ? ' ' : c);
    }
    return true;
}

static bool outside(rlp_find_reader_t *r, char c) {
    if (c >= '0' && c <= '9') {
        r->number = r->in_number ? r->number * 10U + (uint32_t)(c - '0') : (uint32_t)(c - '0');
        r->in_number = true;
        return true;
    }
    if (r->in_number) {
        r->in_number = false;
        take_number(r);
    }
    switch (c) {
    case '{':
    case '[':
        if (r->depth >= 30U) return false;
        r->depth++;
        if (c == '{') r->objects |= 1UL << r->depth;
        else r->objects &= ~(1UL << r->depth);
        r->want_key = c == '{';
        return true;
    case '}':
    case ']': {
        if (r->depth == 0U || is_object(r) != (c == '}')) return false;
        const bool full = c == '}' && r->depth == item_depth(r) && !take_item(r);
        r->depth--;
        r->want_key = false;
        return !full;
    }
    case ',':
        r->want_key = is_object(r);
        return true;
    case '"':
        r->in_str = true;
        r->is_key = r->want_key;
        r->cut = false;
        if (r->is_key) r->key_len = 0;
        else r->text_len = 0;
        return true;
    default:
        return r->depth > 0U || c == ' ' || c == '\n' || c == '\r' || c == '\t';
    }
}

bool rlp_find_feed(rlp_find_reader_t *r, const uint8_t *data, size_t len) {
    if (r->bad || r->more) return false;
    for (size_t i = 0; i < len; ++i) {
        const char c = (char)data[i];
        if (r->in_str ? in_text(r, c) : outside(r, c)) continue;
        if (!r->more) r->bad = true;
        return false;
    }
    return true;
}

/* ---- addresses ---- */

static bool is_word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
}

bool rlp_find_is_project(const char *typed, char *out, size_t cap) {
    static const char *const k_front[] = { "https://", "http://", "www.", "github.com/" };
    bool address = false;
    while (*typed == ' ') ++typed;
    for (size_t i = 0; i < sizeof(k_front) / sizeof(k_front[0]); ++i) {
        const size_t n = strlen(k_front[i]);
        size_t k = 0;
        while (k < n && low(typed[k]) == k_front[i][k]) ++k;
        if (k < n) continue;
        typed += n;
        address = i == 3U;
        if (i < 3U && strncmp(typed, "www.", 4) != 0 && low(typed[0]) != 'g') return false; /* Another site */
    }
    size_t n = 0, slash = 0;
    for (; typed[n] && typed[n] != ' ' && typed[n] != '?' && typed[n] != '#'; ++n) {
        if (typed[n] == '/') {
            if (slash > 0U) break; /* The rest is a place in the project */
            slash = n;
            if (n == 0U) return false;
        } else if (!is_word(typed[n])) {
            return false;
        }
    }
    const char *rest = typed + n;
    if (!address) { /* "ir/tv remote" are words, not a project */
        while (*rest == ' ') ++rest;
        if (*rest != '\0') return false;
    }
    if (n > slash + 5U && strncmp(typed + n - 4U, ".git", 4) == 0) n -= 4U;
    if (slash == 0U || n == slash + 1U || n >= cap) return false;
    if (typed[0] == '.' || (n == slash + 2U && typed[slash + 1U] == '.') || strncmp(typed + slash, "/..", 3) == 0) return false;
    memcpy(out, typed, n);
    out[n] = '\0';
    return true;
}

static bool add(char *out, size_t cap, size_t *n, const char *s, bool encode) {
    static const char kHex[] = "0123456789ABCDEF";
    for (; *s; ++s) {
        const bool plain = !encode || is_word(*s) || *s == '/' || *s == '~';
        if (*n + (plain ? 1U : 3U) >= cap) return false;
        if (plain) {
            out[(*n)++] = *s;
        } else {
            out[(*n)++] = '%';
            out[(*n)++] = kHex[(uint8_t)*s >> 4];
            out[(*n)++] = kHex[*s & 15];
        }
    }
    out[*n] = '\0';
    return true;
}

bool rlp_find_search_url(const char *words, rlp_find_kind_t kind, uint8_t page, char *out, size_t cap) {
    size_t n = 0;
    char tail[8];
    snprintf(tail, sizeof(tail), "%u", (unsigned)page);
    return add(out, cap, &n, "https://api.github.com/search/repositories?per_page=12&page=", false) &&
           add(out, cap, &n, tail, false) && add(out, cap, &n, "&q=", false) && add(out, cap, &n, words, true) &&
           add(out, cap, &n, k_kinds[kind < RLP_FIND_KINDS ? kind : 0].also, true);
}

bool rlp_find_file_url(const char *repo, const rlp_find_file_t *f, char *out, size_t cap) {
    size_t n = 0;
    if (f->release) {
        return add(out, cap, &n, "https://github.com/", false) && add(out, cap, &n, repo, false) &&
               add(out, cap, &n, "/releases/download/", false) && add(out, cap, &n, f->path, true);
    }
    return add(out, cap, &n, "https://raw.githubusercontent.com/", false) && add(out, cap, &n, repo, false) &&
           add(out, cap, &n, "/HEAD/", false) && add(out, cap, &n, f->path, true);
}

bool rlp_find_card_name(const char *path, char *out, size_t cap) {
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    size_t len = strcspn(name, "?#"), n = 0;
    const char *dot = NULL;
    for (size_t i = 0; i < len; ++i) if (name[i] == '.') dot = name + i;
    if (!dot || cap < 16U) return false;
    const size_t end = (size_t)(name + len - dot), max = (cap - 1U < RLP_DLL_FILE_MAX ? cap - 1U : RLP_DLL_FILE_MAX);
    if (end > 10U) return false;
    for (const char *p = name; p < dot && n + end < max; ++p) {
        const char c = (unsigned char)*p < 0x20U || (unsigned char)*p > 0x7EU || strchr("/\\:*?\"<>|", *p) ? '_' : *p;
        if (n == 0U && (c == '.' || c == ' ')) continue;
        out[n++] = c;
    }
    if (n == 0U) out[n++] = '_';
    memcpy(out + n, dot, end);
    out[n + end] = '\0';
    return rlp_dll_file_ok(out);
}
