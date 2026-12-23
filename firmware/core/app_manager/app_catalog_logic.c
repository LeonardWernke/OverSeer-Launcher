#include "app_manager/app_catalog_logic.h"

#include "board.h"
#include <string.h>
#include "app_manager/app_info_table.h"

#define RLP_APP_INFO_COUNT (sizeof(k_app_info) / sizeof(k_app_info[0]))

static bool is_ws(uint8_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool is_obj_at(const rlp_cat_parser_t *p, uint8_t depth) {
    return depth > 0U && depth <= 16U && ((p->obj_mask >> (depth - 1U)) & 1U) != 0U;
}

static void set_obj_at(rlp_cat_parser_t *p, uint8_t depth, bool is_obj) {
    if (depth == 0U || depth > 16U) return;
    uint16_t bit = (uint16_t)(1U << (depth - 1U));
    if (is_obj) p->obj_mask |= bit;
    else p->obj_mask &= (uint16_t)(~bit);
}

static void append_char(rlp_cat_parser_t *p, uint8_t c) {
    if (c < 0x20U || c == 0x7FU) return;
    if (c > 0x7EU) c = '?';
    if (p->str_is_key) {
        if (p->key_len + 1U < sizeof(p->key)) {
            p->key[p->key_len++] = (char)c;
            p->key[p->key_len] = '\0';
        }
    } else {
        if (p->str_len + 1U < sizeof(p->str)) {
            p->str[p->str_len++] = (char)c;
            p->str[p->str_len] = '\0';
        } else {
            p->str_trunc = true;
        }
    }
}

static void copy_field(char *dst, size_t cap, const char *src) {
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1U;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static int hex_val(uint8_t c) {
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return 10 + (int)(c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (int)(c - 'A');
    return -1;
}

static void apply_str_value(rlp_cat_parser_t *p) {
    if (p->item_depth == 0U || p->depth != p->item_depth) return;
    if (p->mode == RLP_CAT_MODE_LIST) {
        if (strcmp(p->key, "fid") == 0) copy_field(p->cur_item.fid, sizeof(p->cur_item.fid), p->str);
        else if (strcmp(p->key, "name") == 0) copy_field(p->cur_item.name, sizeof(p->cur_item.name), p->str);
        else if (strcmp(p->key, "author") == 0) copy_field(p->cur_item.author, sizeof(p->cur_item.author), p->str);
    } else {
        if (strcmp(p->key, "version") == 0) {
            copy_field(p->cur_ver.version, sizeof(p->cur_ver.version), p->str);
        } else if (strcmp(p->key, "published_at") == 0) {
            copy_field(p->cur_ver.date, sizeof(p->cur_ver.date), p->str);
        } else if (strcmp(p->key, "file") == 0) {
            if (!p->str_trunc && strncmp(p->str, "https://", 8) == 0) {
                copy_field(p->cur_ver.url, sizeof(p->cur_ver.url), p->str);
            } else {
                p->cur_ver.url[0] = '\0';
            }
        }
    }
}

static uint32_t sat_add(uint32_t a, uint32_t b) {
    return (b > UINT32_MAX - a) ? UINT32_MAX : (a + b);
}

static void apply_num_value(rlp_cat_parser_t *p) {
    if (p->num_neg) return;
    if (p->mode == RLP_CAT_MODE_LIST && p->depth == 1U && strcmp(p->key, "total") == 0) {
        p->total = (p->num_val > 65535U) ? 65535U : (uint16_t)p->num_val;
        p->have_total = true;
        return;
    }
    if (p->mode == RLP_CAT_MODE_VERSIONS && p->item_depth != 0U && p->depth == p->item_depth) {
        if (strcmp(p->key, "Fs") == 0) p->cur_ver.file_size = p->num_val;
        else if (strcmp(p->key, "as") == 0) p->cur_ver.app_size = p->num_val;
        else if (strcmp(p->key, "ss") == 0) p->cur_ss = p->num_val;
        else if (strcmp(p->key, "fs") == 0) p->cur_fs = p->num_val;
        else if (strcmp(p->key, "fs2") == 0) p->cur_fs2 = p->num_val;
    }
}

static void close_item(rlp_cat_parser_t *p) {
    if (p->mode == RLP_CAT_MODE_LIST) {
        if (p->cur_item.fid[0] != '\0') {
            if (p->seen_items >= p->skip_items && p->item_count < p->item_cap) {
                p->items[p->item_count++] = p->cur_item;
            }
            if (p->seen_items < 65535U) p->seen_items++;
        }
        memset(&p->cur_item, 0, sizeof(p->cur_item));
    } else {
        if (p->cur_ver.version[0] != '\0' && p->ver_count < p->ver_cap) {
            p->cur_ver.data_size = sat_add(sat_add(p->cur_ss, p->cur_fs), p->cur_fs2);
            p->versions[p->ver_count++] = p->cur_ver;
        }
        memset(&p->cur_ver, 0, sizeof(p->cur_ver));
        p->cur_ss = p->cur_fs = p->cur_fs2 = 0U;
    }
}

static void finish_num(rlp_cat_parser_t *p) {
    if (!p->in_num) return;
    p->in_num = false;
    apply_num_value(p);
    p->num_val = 0U;
    p->num_neg = false;
    p->num_frac = false;
}

static void finish_lit(rlp_cat_parser_t *p) {
    p->in_lit = false;
    p->lit_len = 0U;
}

static rlp_cat_parse_err_t fail_cat(rlp_cat_parser_t *p) {
    p->err = RLP_CAT_PARSE_ERR;
    return RLP_CAT_PARSE_ERR;
}

void rlp_cat_parser_init_list(rlp_cat_parser_t *p, rlp_cat_l_item_t *out,
                              size_t cap, uint16_t skip) {
    memset(p, 0, sizeof(*p));
    p->mode = RLP_CAT_MODE_LIST;
    p->items = out;
    p->item_cap = cap;
    p->skip_items = skip;
}

void rlp_cat_parser_init_versions(rlp_cat_parser_t *p, rlp_cat_l_version_t *out,
                                  size_t cap) {
    memset(p, 0, sizeof(*p));
    p->mode = RLP_CAT_MODE_VERSIONS;
    p->versions = out;
    p->ver_cap = cap;
}

rlp_cat_parse_err_t rlp_cat_parser_feed(rlp_cat_parser_t *p, const uint8_t *data, size_t len) {
    if (!p || (!data && len > 0U)) return RLP_CAT_PARSE_ERR;
    if (p->err != RLP_CAT_PARSE_OK) return p->err;

    for (size_t i = 0U; i < len; ++i) {
        uint8_t c = data[i];

        if (p->in_str) {
            if (p->u_left > 0U) {
                int hv = hex_val(c);
                if (hv < 0) return fail_cat(p);
                p->u_val = (uint16_t)((p->u_val << 4) | (uint16_t)hv);
                p->u_left--;
                if (p->u_left == 0U) {
                    if (p->u_val >= 0x20U && p->u_val <= 0x7EU) {
                        append_char(p, (uint8_t)p->u_val);
                    } else if (p->u_val > 0x7EU) {
                        append_char(p, '?');
                    }
                    p->u_val = 0U;
                }
                continue;
            }
            if (p->esc) {
                p->esc = false;
                if (c == 'u') {
                    p->u_left = 4U;
                    p->u_val = 0U;
                } else if (c == '"' || c == '\\' || c == '/') {
                    append_char(p, c);
                } else if (c == 'b' || c == 'f' || c == 'n' || c == 'r' || c == 't') {
                    /* Control characters dropped. */
                } else {
                    return fail_cat(p);
                }
                continue;
            }
            if (c == '\\') {
                p->esc = true;
            } else if (c == '"') {
                p->in_str = false;
                if (!p->str_is_key) {
                    apply_str_value(p);
                }
            } else if (c < 0x20U) {
                /* Raw control character inside JSON string: drop. */
            } else {
                append_char(p, c);
            }
            continue;
        }

        if (p->in_num) {
            if (c >= '0' && c <= '9') {
                if (!p->num_frac) {
                    uint32_t d = (uint32_t)(c - '0');
                    if (p->num_val > (UINT32_MAX - d) / 10U) p->num_val = UINT32_MAX;
                    else p->num_val = p->num_val * 10U + d;
                }
                continue;
            }
            if (c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') {
                p->num_frac = true;
                continue;
            }
            finish_num(p);
        }

        if (p->in_lit) {
            if ((c >= 'a' && c <= 'z')) {
                if (++p->lit_len > 8U) return fail_cat(p);
                continue;
            }
            finish_lit(p);
        }

        if (is_ws(c)) continue;

        switch (c) {
        case '{':
            if (p->depth >= 16U) return fail_cat(p);
            p->depth++;
            set_obj_at(p, p->depth, true);
            p->expect_key = true;
            if (p->in_arr_depth != 0U && p->depth == p->in_arr_depth + 1U && p->item_depth == 0U) {
                p->item_depth = p->depth;
                if (p->mode == RLP_CAT_MODE_LIST) {
                    memset(&p->cur_item, 0, sizeof(p->cur_item));
                } else {
                    memset(&p->cur_ver, 0, sizeof(p->cur_ver));
                    p->cur_ss = p->cur_fs = p->cur_fs2 = 0U;
                }
            }
            break;
        case '}':
            if (!is_obj_at(p, p->depth)) return fail_cat(p);
            if (p->item_depth != 0U && p->depth == p->item_depth) {
                close_item(p);
                p->item_depth = 0U;
            }
            p->depth--;
            p->expect_key = false;
            p->key[0] = '\0';
            p->key_len = 0U;
            break;
        case '[':
            if (p->depth >= 16U) return fail_cat(p);
            if (p->depth == 1U && p->in_arr_depth == 0U) {
                const char *want = (p->mode == RLP_CAT_MODE_LIST) ? "items" : "versions";
                if (strcmp(p->key, want) == 0) {
                    p->in_arr_depth = (uint8_t)(p->depth + 1U);
                }
            }
            p->depth++;
            set_obj_at(p, p->depth, false);
            p->expect_key = false;
            break;
        case ']':
            if (p->depth == 0U || is_obj_at(p, p->depth)) return fail_cat(p);
            if (p->in_arr_depth == p->depth) {
                p->in_arr_depth = 0U;
            }
            p->depth--;
            p->expect_key = false;
            break;
        case ':':
            p->expect_key = false;
            break;
        case ',':
            p->expect_key = is_obj_at(p, p->depth);
            if (p->expect_key) {
                p->key[0] = '\0';
                p->key_len = 0U;
            }
            break;
        case '"':
            p->in_str = true;
            p->esc = false;
            p->u_left = 0U;
            p->u_val = 0U;
            p->str_is_key = is_obj_at(p, p->depth) && p->expect_key;
            if (p->str_is_key) {
                p->key[0] = '\0';
                p->key_len = 0U;
            } else {
                p->str[0] = '\0';
                p->str_len = 0U;
                p->str_trunc = false;
            }
            break;
        case '-':
            p->in_num = true;
            p->num_neg = true;
            p->num_frac = false;
            p->num_val = 0U;
            break;
        case 't':
        case 'f':
        case 'n':
            p->in_lit = true;
            p->lit_len = 1U;
            break;
        default:
            if (c >= '0' && c <= '9') {
                p->in_num = true;
                p->num_neg = false;
                p->num_frac = false;
                p->num_val = (uint32_t)(c - '0');
            } else {
                return fail_cat(p);
            }
            break;
        }
    }
    return RLP_CAT_PARSE_OK;
}

rlp_cat_parse_err_t rlp_cat_parser_finish(rlp_cat_parser_t *p) {
    if (!p) return RLP_CAT_PARSE_ERR;
    if (p->err != RLP_CAT_PARSE_OK) return p->err;
    if (p->in_str) return fail_cat(p);
    finish_num(p);
    finish_lit(p);
    if (p->depth != 0U) return fail_cat(p);
    if (p->mode == RLP_CAT_MODE_LIST && !p->have_total) {
        p->total = p->seen_items;
    }
    return RLP_CAT_PARSE_OK;
}

static size_t find_app_info(const char *fid) {
    size_t lo = 0U, hi = RLP_APP_INFO_COUNT;
    if (!fid || !fid[0]) return RLP_APP_INFO_COUNT;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2U;
        int cmp = strcmp(k_app_info[mid].fid, fid);
        if (cmp == 0) return mid;
        if (cmp < 0) lo = mid + 1U;
        else hi = mid;
    }
    return RLP_APP_INFO_COUNT;
}

static char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int cmp_ci(const char *a, const char *b) {
    while (*a && *b) {
        int d = (int)(unsigned char)ascii_lower(*a) - (int)(unsigned char)ascii_lower(*b);
        if (d != 0) return d;
        a++;
        b++;
    }
    return (int)(unsigned char)ascii_lower(*a) - (int)(unsigned char)ascii_lower(*b);
}

static bool ci_contains(const char *hay, const char *needle, size_t nlen) {
    if (!hay || nlen == 0U) return false;
    for (const char *p = hay; *p; ++p) {
        size_t i = 0U;
        while (i < nlen && p[i] && ascii_lower(p[i]) == ascii_lower(needle[i])) i++;
        if (i == nlen) return true;
    }
    return false;
}

const char *rlp_cat_about(const char *fid) {
    size_t idx = find_app_info(fid);
    return (idx < RLP_APP_INFO_COUNT) ? k_app_info[idx].about : NULL;
}

const char *rlp_cat_direct_url(const char *fid) {
    size_t idx = find_app_info(fid);
    return (idx < RLP_APP_INFO_COUNT) ? k_app_info[idx].url : NULL;
}

const char *rlp_cat_project(const char *fid) {
    size_t idx = find_app_info(fid);
    return (idx < RLP_APP_INFO_COUNT) ? k_app_info[idx].project : NULL;
}

static bool pick_comes_before(size_t a, size_t b) {
    bool a_url = (k_app_info[a].url != NULL);
    bool b_url = (k_app_info[b].url != NULL);
    if (a_url != b_url) return a_url;
    int d = cmp_ci(k_app_info[a].name, k_app_info[b].name);
    if (d != 0) return d < 0;
    return strcmp(k_app_info[a].fid, k_app_info[b].fid) < 0;
}

size_t rlp_cat_picks(const char *query, rlp_cat_l_item_t *out, size_t skip, size_t max, uint16_t *total) {
    const char *q = query ? query : "";
    while (*q == ' ' || *q == '\t') q++;
    size_t qlen = strlen(q);
    while (qlen > 0U && (q[qlen - 1U] == ' ' || q[qlen - 1U] == '\t')) qlen--;

    uint16_t idxs[RLP_APP_INFO_COUNT];
    size_t count = 0U;
    for (size_t i = 0U; i < RLP_APP_INFO_COUNT; ++i) {
        bool is_pick = (k_app_info[i].url != NULL) || (k_app_info[i].from != NULL && k_app_info[i].to != NULL);
        if (!is_pick) continue;
        if (qlen > 0U &&
            !ci_contains(k_app_info[i].name, q, qlen) &&
            !ci_contains(k_app_info[i].about, q, qlen)) {
            continue;
        }
        size_t pos = count;
        while (pos > 0U && pick_comes_before(i, idxs[pos - 1U])) {
            idxs[pos] = idxs[pos - 1U];
            pos--;
        }
        idxs[pos] = (uint16_t)i;
        count++;
    }

    if (total) *total = (count > 65535U) ? 65535U : (uint16_t)count;
    if (!out || max == 0U || skip >= count) return 0U;
    size_t n = count - skip;
    if (n > max) n = max;
    for (size_t i = 0U; i < n; ++i) {
        const size_t idx = idxs[skip + i];
        memset(&out[i], 0, sizeof(out[i]));
        copy_field(out[i].fid, sizeof(out[i].fid), k_app_info[idx].fid);
        copy_field(out[i].name, sizeof(out[i].name), k_app_info[idx].name);
        if (k_app_info[idx].author) {
            copy_field(out[i].author, sizeof(out[i].author), k_app_info[idx].author);
        }
    }
    return n;
}

bool rlp_cat_direct_version(const char *fid, rlp_cat_l_version_t *out) {
    const char *url = rlp_cat_direct_url(fid);
    if (!url || !out) return false;
    if (strlen(url) >= sizeof(out->url)) return false;
    memset(out, 0, sizeof(*out));
    copy_field(out->version, sizeof(out->version), "latest");
    copy_field(out->url, sizeof(out->url), url);
    return true;
}

const char *rlp_cat_fid_by_name(const char *name) {
    if (!name || !name[0]) return NULL;
    for (size_t i = 0U; i < RLP_APP_INFO_COUNT; ++i) {
        if (strcmp(k_app_info[i].name, name) == 0) return k_app_info[i].fid;
    }
    return NULL;
}

bool rlp_cat_swap_board(const char *fid, char *url, size_t cap) {
    /* The table knows the file names for the ESP32-2432S024R only. */
    if (!RLP_HAS_APP_FIX || !fid || !url || cap == 0U) return false;
    size_t idx = find_app_info(fid);
    if (idx >= RLP_APP_INFO_COUNT) return false;
    const char *from = k_app_info[idx].from;
    const char *to = k_app_info[idx].to;
    if (!from || !to) return false;
    char *slash = strrchr(url, '/');
    char *seg = slash ? (slash + 1) : url;
    char *hit = strstr(seg, from);
    if (!hit) return false;
    size_t len = strlen(url);
    size_t flen = strlen(from);
    size_t tlen = strlen(to);
    if (len - flen >= cap || tlen >= cap - (len - flen)) return false;
    size_t tail_len = strlen(hit + flen);
    memmove(hit + tlen, hit + flen, tail_len + 1U);
    memcpy(hit, to, tlen);
    return true;
}

static bool is_iso_date(const char *s) {
    if (!s || strlen(s) != 10U) return false;
    if (s[4] != '-' || s[7] != '-') return false;
    for (size_t i = 0U; i < 10U; ++i) {
        if (i == 4U || i == 7U) continue;
        if (s[i] < '0' || s[i] > '9') return false;
    }
    return true;
}

bool rlp_cat_is_newer(const char *have_date, const char *new_date) {
    return is_iso_date(have_date) && is_iso_date(new_date) && strcmp(new_date, have_date) > 0;
}

static bool has_word(const char *s, const char *upper) {
    for (; *s; ++s) {
        size_t i = 0U;
        while (upper[i]) {
            char c = s[i];
            if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            if (c != upper[i]) break;
            i++;
        }
        if (upper[i] == '\0') return true;
    }
    return false;
}

rlp_cat_board_t rlp_cat_board_of(const char *url) {
    const char *name = url ? strrchr(url, '/') : NULL;
    if (!name) return RLP_CAT_BOARD_UNKNOWN;
    static const char *const kThis[] = { RLP_CATALOG_WORDS };
    for (size_t i = 0U; i < sizeof(kThis) / sizeof(kThis[0]); ++i) {
        if (kThis[i][0] && has_word(name, kThis[i])) return RLP_CAT_BOARD_THIS;
    }
    /* A category of its own holds only files for this board. */
    if (!kThis[0][0]) return RLP_CAT_BOARD_UNKNOWN;
    static const char *const kOther[] = {
        "S024R", "S024_GUITION", "W328R", "S028", "S022", "S024C", "S032", "S035", "1USB", "2USB", "2-USB",
    };
    for (size_t i = 0U; i < sizeof(kOther) / sizeof(kOther[0]); ++i) {
        if (has_word(name, kOther[i])) return RLP_CAT_BOARD_OTHER;
    }
    return RLP_CAT_BOARD_UNKNOWN;
}

bool rlp_cat_url_encode(const char *in, char *out, size_t cap) {
    static const char kHex[] = "0123456789ABCDEF";
    if (!out || cap == 0U) return false;
    if (!in) {
        out[0] = '\0';
        return true;
    }
    size_t w = 0U;
    for (const char *p = in; *p != '\0'; ++p) {
        unsigned char c = (unsigned char)*p;
        bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (safe) {
            if (w + 1U >= cap) {
                out[w] = '\0';
                return false;
            }
            out[w++] = (char)c;
        } else {
            if (w + 3U >= cap) {
                out[w] = '\0';
                return false;
            }
            out[w++] = '%';
            out[w++] = kHex[(c >> 4) & 0x0FU];
            out[w++] = kHex[c & 0x0FU];
        }
    }
    out[w] = '\0';
    return true;
}
