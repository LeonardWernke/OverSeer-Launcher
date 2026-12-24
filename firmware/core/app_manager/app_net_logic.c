#include "app_manager/app_net_logic.h"

#include <string.h>

#include "app_manager/net_image.h"
#include "app_manager/net_sigs.h"

#define MAX_SEGS  16U
#define MAX_AHEAD 64U
#define MAX_CALLS 24U
#define HASH_START 0xCBF29CE484222325ULL
#define HASH_STEP  0x100000001B3ULL

typedef struct { uint32_t addr, len; const uint8_t *p; } seg_t;
typedef struct { seg_t s[MAX_SEGS]; uint32_t n; const uint8_t *img; } app_t;

/* The kinds of instructions, as in scripts/make_app_net_sigs.py */
enum { T_L32I = 1, T_S32I, T_ADD, T_ADDI, T_MOVI, T_BRZ, T_OR, T_RET, T_RETW, T_N, T_N13, T_L32R, T_CALL, T_J, T_BI,
       T_ENTRY, T_BX, T_B7, T_LS, T_CALLX, T_W };
#define TOK(kind, v) (((uint32_t)(kind) << 24) | (uint32_t)(v))
#define NOP3 TOK(T_OR, 0x111U)

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* One instruction. 0: none that counts. *to: target of a call, *lit: place of the value of l32r. */
static uint32_t decode(const uint8_t *b, uint32_t pc, uint32_t *size, uint32_t *to, uint32_t *lit) {
    const uint32_t x = b[0], y = b[1], op = x & 15U, t = x >> 4, s = y & 15U, r = y >> 4;
    *to = *lit = 0U;
    *size = op >= 8U ? 2U : 3U;
    switch (op) {
        case 8:  return TOK(T_L32I, t << 14 | s << 10 | r * 4U);
        case 9:  return TOK(T_S32I, t << 14 | s << 10 | r * 4U);
        case 10: return TOK(T_ADD, r << 8 | s << 4 | t);
        case 11: return TOK(T_ADDI, r << 12 | s << 8 | (t ? t : 0xFFU));
        case 12: {
            if (t >= 8U) return TOK(T_BRZ, (t < 12U ? 0U : 1U) << 4 | s);
            const uint32_t v = (t & 7U) << 4 | r;
            return TOK(T_MOVI, s << 12 | ((v >= 96U ? v - 128U : v) & 0xFFFU));
        }
        case 13:
            if (r == 0U) return TOK(T_OR, t << 8 | s << 4 | s);
            if (r != 15U) return TOK(T_N13, r << 8 | t << 4 | s);
            return t == 3U ? 0U : t == 0U ? TOK(T_RET, 0U) : t == 1U ? TOK(T_RETW, 0U) : TOK(T_N, t << 8 | s);
        case 14: case 15: return TOK(T_N, x << 8 | y);
        default: break;
    }
    const uint32_t z = b[2], w = x | y << 8 | z << 16;
    switch (op) {
        case 1:
            *lit = ((pc + 3U) & ~3U) + ((w >> 8 | 0xFFFF0000U) << 2);
            return TOK(T_L32R, t);
        case 5:
            *to = (pc & ~3U) + 4U + (((w >> 6) | (w >> 23 ? 0xFFFC0000U : 0U)) << 2);
            return TOK(T_CALL, t & 3U);
        case 6: {
            const uint32_t n = t & 3U, m = x >> 6;
            if (n == 0U) return TOK(T_J, 0U);
            if (n == 1U) return TOK(T_BRZ, m << 4 | s);
            if (n == 3U && m == 0U) return TOK(T_ENTRY, s << 12 | w >> 12);
            return TOK(n == 2U ? T_BI : T_BX, m << 8 | s << 4 | r);
        }
        case 7: return TOK(T_B7, r << 8 | s << 4 | t);
        case 2:
            if (r == 10U) return TOK(T_MOVI, t << 12 | s << 8 | z);
            if (r == 2U)  return TOK(T_L32I, t << 14 | s << 10 | z * 4U);
            if (r == 6U)  return TOK(T_S32I, t << 14 | s << 10 | z * 4U);
            if (r == 12U) return TOK(T_ADDI, t << 12 | s << 8 | z);
            return TOK(T_LS, r << 16 | t << 12 | s << 8 | z);
        case 0:
            if (w == 0x0020F0U) return 0U;
            if (w == 0x80U) return TOK(T_RET, 0U);
            if (w == 0x90U) return TOK(T_RETW, 0U);
            if ((w & 0xFFF0CFU) == 0xC0U) return TOK(T_CALLX, (t & 3U) << 4 | s);
            if (z == 0x80U) return TOK(T_ADD, r << 8 | s << 4 | t);
            if (z == 0x20U) return TOK(T_OR, r << 8 | s << 4 | t);
            break;
        default: break;
    }
    return TOK(T_W, w);
}

/* Target of a jump inside the function, relative to it. 0: none. *on: the next instruction follows. */
static int32_t flow(const uint8_t *b, bool *on) {
    const uint32_t x = b[0], y = b[1], op = x & 15U, t = x >> 4;
    *on = true;
    if (op == 12U) return t >= 8U ? (int32_t)(4U + ((t & 3U) << 4 | y >> 4)) : 0;
    if (op == 13U) {
        *on = !(y == 0xF0U && t < 2U);
        return 0;
    }
    if (op >= 8U) return 0;
    const uint32_t z = b[2], w = x | y << 8 | z << 16;
    const int32_t near = 4 + (int32_t)(int8_t)z;
    if (op == 6U) {
        const uint32_t n = t & 3U, m = x >> 6;
        if (n == 0U) {
            *on = false;
            return 4 + (int32_t)(w >> 6) - (w >> 23 ? 0x40000 : 0);
        }
        if (n == 1U) return 4 + (int32_t)(w >> 12) - (w >> 23 ? 0x1000 : 0);
        if (n == 3U && m == 0U) return 0;
        return n == 3U && m == 1U && y >> 4 >= 8U ? (int32_t)(4U + z) : near;
    }
    if (op == 7U) return near;
    *on = !(w == 0x80U || w == 0x90U || (w & 0xFFF0FFU) == 0xA0U);
    return 0;
}

static uint32_t value_at(const app_t *a, uint32_t addr) {
    for (uint32_t i = 0; i < a->n; ++i) {
        const seg_t *s = &a->s[i];
        if (addr >= s->addr && addr - s->addr < s->len && s->len - (addr - s->addr) >= 4U) return rd32(s->p + (addr - s->addr));
    }
    return 0U;
}

/* Walks through the first `count` instructions of a function the way the processor could, without the filling
 * after jumps. Returns their hash, 0: the function ends sooner. calls: targets, if wanted. */
static uint64_t walk(const app_t *a, const seg_t *s, uint32_t off, uint32_t count, uint32_t *calls) {
    uint32_t ahead[MAX_AHEAD], n_ahead = 0, n = 0, n_calls = 0, held = 0, held_lit = 0;
    uint64_t h = HASH_START;
    bool on = true;
    /* The last one is held back: l32r and callx together are one call */
    while (on || n_ahead > 0U) {
        if (!on) { /* The nearest place that a jump leads to */
            uint32_t best = UINT32_MAX, k = 0;
            for (uint32_t i = 0; i < n_ahead; ++i) {
                if (ahead[i] < off) continue;
                if (ahead[i] < best) best = ahead[i];
                ahead[k++] = ahead[i];
            }
            n_ahead = k;
            if (best == UINT32_MAX) break;
            off = best;
        }
        if (off + 3U > s->len) return 0U;
        uint32_t size, to, lit;
        uint32_t t = decode(s->p + off, s->addr + off, &size, &to, &lit);
        const int32_t jump = flow(s->p + off, &on);
        if (jump > 0) {
            if (n_ahead == MAX_AHEAD) { /* Drop what lies behind */
                uint32_t k = 0;
                for (uint32_t i = 0; i < n_ahead; ++i) if (ahead[i] > off) ahead[k++] = ahead[i];
                n_ahead = k;
                if (n_ahead == MAX_AHEAD) return 0U;
            }
            ahead[n_ahead++] = off + (uint32_t)jump;
        }
        off += size;
        if (t == 0U || t == NOP3) continue;
        if (t >> 24 == T_CALLX && held == TOK(T_L32R, t & 15U)) {
            t = TOK(T_CALL, t >> 4 & 3U);
            to = calls ? value_at(a, held_lit) : 0U;
        } else if (held) {
            h = (h ^ held) * HASH_STEP;
            if (++n == count) return h;
        }
        held = t;
        held_lit = lit;
        if (calls && t >> 24 == T_CALL && n_calls < MAX_CALLS) calls[n_calls++] = to;
    }
    return held && n + 1U == count ? (h ^ held) * HASH_STEP : 0U;
}

static bool is_code(uint32_t addr) { return addr >= 0x40080000U && addr < 0x40400000U; }

static net_err_t parse(app_t *a, const uint8_t *img, uint32_t len) {
    if (len < 0x100U || img[0] != 0xE9U || img[1] == 0U || img[1] > MAX_SEGS) return NET_BAD_IMAGE;
    uint32_t at = 24U;
    a->img = img;
    for (a->n = 0; a->n < img[1]; ++a->n) {
        if (len - at < 8U) return NET_BAD_IMAGE;
        seg_t *s = &a->s[a->n];
        s->addr = rd32(img + at);
        s->len = rd32(img + at + 4U);
        s->p = img + at + 8U;
        if (s->len > len - at - 8U) return NET_BAD_IMAGE;
        at += 8U + s->len;
    }
    return NET_OK;
}

net_err_t rlp_net_find(const uint8_t *img, uint32_t len, net_found_t *out) {
    app_t a;
    memset(out, 0, sizeof(*out));
    if (parse(&a, img, len) != NET_OK || a.s[0].len < 256U || rd32(a.s[0].p) != 0xABCD5432U) return NET_BAD_IMAGE;
    const char *const version = (const char *)a.s[0].p + 112U; /* esp_app_desc_t.idf_ver */
    const net_lib_t *lib = NULL;
    for (size_t i = 0; i < sizeof(k_net_libs) / sizeof(k_net_libs[0]); ++i) {
        const size_t n = strlen(k_net_libs[i].version);
        if (memcmp(version, k_net_libs[i].version, n) == 0 && (version[n] < '0' || version[n] > '9')) lib = &k_net_libs[i];
    }
    if (!lib) return NET_NO_VERSION;

    struct { const seg_t *seg; uint32_t off, times; } hit[NET_FN_ALL];
    memset(hit, 0, sizeof(hit));
    for (uint32_t i = 0; i < a.n; ++i) {
        const seg_t *const s = &a.s[i];
        if (!is_code(s->addr)) continue;
        /* Functions start at a multiple of 4 with "entry a1" */
        for (uint32_t off = (0U - s->addr) & 3U; off + 3U <= s->len; off += 4U) {
            const uint8_t *const b = s->p + off;
            if (b[0] != 0x36U || (b[1] & 15U) != 1U) continue;
            const uint32_t frame = b[1] >> 4 | (uint32_t)b[2] << 4;
            for (uint32_t f = 0; f < NET_FN_ALL; ++f) {
                if (lib->sigs[f].frame != frame || walk(&a, s, off, lib->sigs[f].count, NULL) != lib->sigs[f].hash) continue;
                hit[f].seg = s;
                hit[f].off = off;
                hit[f].times++;
            }
        }
    }
    for (uint32_t f = 0; f < NET_FN_ALL; ++f) {
        if (hit[f].times != 1U) {
            out->missing = (uint8_t)f;
            return NET_NO_FUNCTION;
        }
        out->fn[f] = hit[f].seg->addr + hit[f].off;
    }

    uint32_t place[64] = { 0 };
    for (uint32_t f = 0; f < NET_FN_ALL; ++f) {
        uint32_t calls[MAX_CALLS] = { 0 };
        walk(&a, hit[f].seg, hit[f].off, lib->sigs[f].count, calls);
        for (uint32_t r = 0; r < lib->rule_count; ++r) {
            const net_rule_t *const q = &lib->rules[r];
            if (q->fn != f) continue;
            const uint32_t to = q->call < MAX_CALLS ? calls[q->call] : 0U;
            if (!is_code(to) || q->to >= sizeof(place) / sizeof(place[0])) return NET_NO_PROOF;
            uint32_t *const want = q->to < NET_FN_ALL ? &out->fn[q->to] : &place[q->to];
            if (*want == 0U) *want = to;
            if (*want != to) return NET_NO_PROOF;
        }
    }

    uint32_t times = 0;
    for (uint32_t i = 0; i < a.n; ++i) {
        for (uint32_t off = 0; off + 4U <= a.s[i].len; off += 4U) {
            if (rd32(a.s[i].p + off) != out->fn[NET_FN_THREAD]) continue;
            out->pointer_at = (uint32_t)(a.s[i].p + off - img);
            times++;
        }
    }
    return times == 1U ? NET_OK : NET_NO_POINTER;
}

/* ---- the module ---- */

_Static_assert(sizeof(k_net_image) % 16U == 0U, "Whole rows");
_Static_assert((NET_AT_KEY + 6U) * 4U <= RLP_NET_START, "The key is in the first bytes");

uint32_t rlp_net_size(void) { return sizeof(k_net_image); }
uint32_t rlp_net_entry(uint32_t at) { return k_net_image[NET_AT_ENTRY] - NET_BASE + at; }

void rlp_net_build(uint32_t *buf, const net_found_t *f, uint32_t at, uint32_t box, const char key[NET_KEY_LEN]) {
    memcpy(buf, k_net_image, sizeof(k_net_image));
    for (size_t i = 0; i < sizeof(k_net_moves) / sizeof(k_net_moves[0]); ++i) buf[k_net_moves[i]] += at - NET_BASE;
    for (uint32_t i = 0; i < NET_FN_NEEDED; ++i) buf[NET_AT_FN + i] = f->fn[i];
    buf[NET_AT_BOX] = box;
    memset(&buf[NET_AT_KEY], 0, 24U);
    memcpy(&buf[NET_AT_KEY], key, NET_KEY_LEN);
}

bool rlp_net_key_of(const uint8_t *start, char key[NET_KEY_LEN + 1U]) {
    if (memcmp(start, k_net_image, 8U) != 0) return false;
    memcpy(key, start + NET_AT_KEY * 4U, NET_KEY_LEN);
    key[NET_KEY_LEN] = '\0';
    return strlen(key) == NET_KEY_LEN;
}
