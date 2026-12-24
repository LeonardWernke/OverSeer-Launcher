#include "app_manager/app_fix_logic.h"

#include <string.h>

#ifdef ESP_PLATFORM
static void sha_start(rlp_fix_sha_t *s) { mbedtls_sha256_init(s); mbedtls_sha256_starts(s, 0); }
static void sha_add(rlp_fix_sha_t *s, const uint8_t *d, size_t n) { mbedtls_sha256_update(s, d, n); }
static void sha_end(rlp_fix_sha_t *s, uint8_t out[32]) { mbedtls_sha256_finish(s, out); }
static void sha_free(rlp_fix_sha_t *s) { mbedtls_sha256_free(s); }
#else
static void sha_start(rlp_fix_sha_t *s) { sha256_init(s); }
static void sha_add(rlp_fix_sha_t *s, const uint8_t *d, size_t n) { sha256_update(s, d, n); }
static void sha_end(rlp_fix_sha_t *s, uint8_t out[32]) { sha256_final(s, out); }
static void sha_free(rlp_fix_sha_t *s) { (void)s; }
#endif

#define TURN_BITS   0x60U /* GS and SS: direction of the rows and of the columns */
#define IMG_HDR     24U
#define HASH_LEN    32U
#define IMG_MAX_PARTS 16U
#define APP_VERSION 0x30U /* Texts in the description at the start of an app */
#define APP_NAME    0x50U
#define SCAN_LEN    22U   /* Longest rule */

static void put(rlp_fix_t *f, uint8_t *p, uint8_t v) {
    f->delta ^= (uint8_t)(*p ^ v);
    *p = v;
}

static bool is_b6_value(uint8_t v) {
    return v == 0x82U || v == 0xA2U || v == 0xC2U;
}

/* movi aN, value: three bytes, the second is 0xA0 plus bits 8 to 11 of the value */
static bool is_movi(const uint8_t *p, uint8_t hi, uint8_t lo) {
    return (p[0] & 0x0FU) == 2U && p[1] == (0xA0U | hi) && p[2] == lo;
}

/* Returns the position of the value for register 0xB6, 0: no match. */
static uint32_t find_b6(const uint8_t *p) {
    /* Command table: command, length (bit 7: followed by a pause), values */
    if (p[0] == 0xB6U && (p[1] & 0x7FU) >= 3U && (p[1] & 0x7FU) <= 4U &&
        (p[2] == 0x08U || p[2] == 0x0AU) && is_b6_value(p[3]) && p[4] == 0x27U) return 3U;
    /* Arduino_GFX: command, "write bytes", number, values */
    if (p[0] == 0xB6U && p[1] == 0x06U && p[2] == 0x03U && (p[3] == 0x08U || p[3] == 0x0AU) &&
        is_b6_value(p[4]) && p[5] == 0x27U) return 4U;
    /* esp_lcd: only the values, in words. The next word is the start of register 0xF6 or similar. */
    if ((p[0] == 0x08U || p[0] == 0x0AU) && is_b6_value(p[1]) && p[2] == 0x27U && p[3] == 0U &&
        p[4] == 0x07U && p[5] == 0U) return 1U;
    /* TFT_eSPI: one call for each byte. movi aN,0xB6 .. movi.n aN,8 .. movi aN,0x82 */
    if (is_movi(p, 0U, 0xB6U)) {
        for (uint32_t i = 8U; i <= 18U; ++i) {
            if (p[i] == p[0] && p[i + 1U] == 0xA0U && is_b6_value(p[i + 2U])) return i + 2U;
        }
    }
    return 0U;
}

/* Tactility: settings {width, height, gap x, gap y, swap, ...} built on the stack:
 *   movi aN,240 / s32i.n aN,a1,o / movi aN,320 / s32i.n aN,a1,o+4 / movi.n aM,1 / s8i aM,a1,o+16 */
static bool is_wrong_size(const uint8_t *p) {
    if (!is_movi(p, 0U, 240U) || !is_movi(p + 5, 1U, 0x40U) || p[0] != p[5]) return false;
    const uint8_t reg = p[0] >> 4;
    if (p[3] != ((reg << 4) | 9U) || p[8] != p[3] || (p[4] & 0x0FU) != 1U || (p[9] & 0x0FU) != 1U) return false;
    const uint8_t at = p[4] >> 4; /* In words */
    if ((p[9] >> 4) != at + 1U) return false;
    if (p[10] != 0x0CU || (p[11] & 0xF0U) != 0x10U) return false;
    return p[12] == (((p[11] & 0x0FU) << 4) | 2U) && p[13] == 0x41U && p[14] == at * 4U + 16U;
}

/* WIFI_INIT_CONFIG_MAGIC (settings and Wi-Fi library) and OSI_MAGIC_VALUE (table and Bluetooth library) */
static void radio_rule(rlp_fix_t *f, uint8_t *p) {
    uint8_t *n, bit;
    if (p[0] == 0x4FU && p[1] == 0x3FU && p[2] == 0x2FU && p[3] == 0x1FU) {
        n = &f->wifi;
        bit = RLP_RADIO_WIFI;
    } else if (p[0] == 0xADU && p[1] == 0xBEU && p[2] == 0xDEU && p[3] == 0xFAU) {
        n = &f->bt;
        bit = RLP_RADIO_BT;
    } else {
        return;
    }
    if (*n < UINT8_MAX) (*n)++;
    if (f->block & bit) put(f, p, (uint8_t)(p[0] ^ *n));
}

bool rlp_fix_blocked(const rlp_fix_t *f) {
    return !((f->block & RLP_RADIO_WIFI) && f->wifi == 1U) && !((f->block & RLP_RADIO_BT) && f->bt == 1U);
}

static void apply_rules(rlp_fix_t *f, uint8_t *p) {
    radio_rule(f, p);
    if (is_wrong_size(p)) {
        put(f, p + 1, 0xA1U);
        put(f, p + 2, 0x40U);
        put(f, p + 6, 0xA0U);
        put(f, p + 7, 240U);
        f->sized++;
    }
    if (f->turn) {
        const uint32_t at = find_b6(p);
        if (at > 0U) {
            put(f, p + at, p[at] ^ TURN_BITS);
            f->turned++;
        }
    }
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_le32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

/* ---- monitor ---- */

#define VEC_ADDR  0x40080000U
#define VEC_NMI   0x2C0U
#define VEC_USER  0x340U
#define VEC_GAP   0x380U /* 64 unused bytes behind the handler for exceptions */
#define MON_ADDR  0x400C0400U
#define MON_SLOW  0x50001000U /* Its buffers in the RTC slow memory, monitor/monitor.ld */
#define MON_SLOW_LEN 0xF00U
#define MON_ENTRY 8U     /* In the monitor: addresses for level 1 and NMI, then the place for the app's own */
#define MON_OWN   16U
#define MON_TOUCH 24U    /* mon_touch in monitor/vectors.S */

static bool is_call0(const uint8_t *p) { return (p[0] & 0x3FU) == 0x05U; }

static uint32_t call0_target(uint32_t at, const uint8_t *p) {
    uint32_t n = ((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)) >> 6;
    if (n & 0x20000U) n |= 0xFFFC0000U;
    return (at & ~3U) + 4U + (n << 2);
}

static void put3(rlp_fix_t *f, uint8_t *p, uint32_t v) {
    for (int i = 0; i < 3; ++i) put(f, p + i, (uint8_t)(v >> (8 * i)));
}

static uint32_t call0(uint32_t at, uint32_t to) {
    return (((to - (at & ~3U) - 4U) >> 2) & 0x3FFFFU) << 6 | 0x05U;
}

/* v: the first RLP_FIX_VECTORS bytes of the interrupt table */
static void add_jumps(rlp_fix_t *f, uint8_t *v) {
    static const uint8_t kNmi[3] = { 0x00, 0xD7, 0x13 }, kUser[3] = { 0x00, 0xD1, 0x13 }; /* wsr a0, EXCSAVE_7 / _1 */
    bool ok = memcmp(v + VEC_NMI, kNmi, 3) == 0 && is_call0(v + VEC_NMI + 3U) &&
              memcmp(v + VEC_USER, kUser, 3) == 0 && is_call0(v + VEC_USER + 3U);
    for (uint32_t i = VEC_GAP; i < RLP_FIX_VECTORS; ++i) if (v[i] != 0U) ok = false;
    if (!ok) return;
    const uint32_t gap = VEC_ADDR + VEC_GAP;
    f->own_user = call0_target(VEC_ADDR + VEC_USER + 3U, v + VEC_USER + 3U);
    put3(f, v + VEC_NMI + 3U, call0(VEC_ADDR + VEC_NMI + 3U, le32(f->monitor + MON_ENTRY + 4U)));
    put3(f, v + VEC_USER + 3U, (VEC_GAP - VEC_USER - 7U) << 6 | 0x06U);  /* j gap */
    put3(f, v + VEC_GAP, 0x03EB00U);                                     /* rsr a0, PRID */
    put3(f, v + VEC_GAP + 3U, 0x02E017U);                                /* bbsi a0, 1, +3: core 1 */
    put3(f, v + VEC_GAP + 6U, call0(gap + 6U, le32(f->monitor + MON_ENTRY)));
    put3(f, v + VEC_GAP + 9U, call0(gap + 9U, f->own_user));
    f->mon = RLP_MON_ADDED;
}

static bool overlaps(uint32_t addr, uint32_t len, uint32_t bus) {
    return addr < bus + 0x2000U && addr + len > bus + (MON_ADDR & 0x1FFFU);
}

uint32_t rlp_fix_monitor_room(uint32_t monitor_len) { return 8U + monitor_len + 16U; }

static bool emit(rlp_fix_t *f, uint32_t n) {
    if (n == 0U) return true;
    sha_add(&f->sha_out, f->buf, n);
    if (!f->write(f->user, f->out_off, f->buf, n)) return false;
    memmove(f->buf, f->buf + n, f->fill - n);
    f->fill -= n;
    f->out_off += n;
    f->scanned = f->scanned > n ? f->scanned - n : 0U;
    return true;
}

/* Tactility 0.7 for the 2432S024R draws its picture turned by 180 degrees against its own touch, so
 * every tap lands in the opposite corner. Its picture is always turned: then both match. */
static bool needs_turn(const uint8_t *app) {
    return memcmp(app + APP_VERSION, "0.7.", 4) == 0 && memcmp(app + APP_NAME, "Tactility", 10) == 0;
}

/* Bytes at the end of buf that must stay: the interrupt table is changed in one piece. */
static uint32_t keep(const rlp_fix_t *f) {
    if (f->vec_at == 0U || f->vec_done) return RLP_FIX_KEEP;
    const uint32_t have = f->out_off + f->fill - f->vec_at;
    return have > RLP_FIX_KEEP ? have : RLP_FIX_KEEP;
}

static void look_for_table(rlp_fix_t *f) {
    if (f->vec_at == 0U || f->vec_done || f->out_off + f->fill < f->vec_at + RLP_FIX_VECTORS) return;
    f->vec_done = true;
    if (f->more && !f->conflict) add_jumps(f, f->buf + (f->vec_at - f->out_off));
}

/* New bytes behind the last part. The checksum covers the content of a part, not its header. */
static bool append(rlp_fix_t *f, const uint8_t *d, uint32_t n, bool content) {
    for (uint32_t i = 0; i < n; ++i) {
        if (f->fill == RLP_FIX_BUF && !emit(f, f->fill)) return false;
        f->buf[f->fill++] = d[i];
        if (content) f->delta ^= d[i];
    }
    return true;
}

/* ---- room behind the code ---- */

static void scan(rlp_fix_t *f, uint32_t len);

#define IROM_ADDR 0x400D0000U
#define IROM_END  0x40400000U
#define DROM_ADDR 0x3F400000U
#define DROM_END  0x3F800000U

/* The header of a part was just stored. The part with the code gets longer. */
static void make_room(rlp_fix_t *f) {
    const uint32_t addr = le32(f->hdr), len = le32(f->hdr + 4);
    const bool code = addr >= IROM_ADDR && addr < IROM_END, data = addr >= DROM_ADDR && addr < DROM_END;
    if (f->room_in != 0U && (code || data)) f->conflict = true; /* Mapped parts cannot move in the file */
    if (!f->more || f->room == 0U || f->room_in != 0U || !code || (len & 3U) || addr + len + f->room + 16U > IROM_END) return;
    f->room_in = f->next_hdr;
    const uint32_t gap = (0U - (addr + len)) & 15U;
    f->room_at = f->next_hdr + gap;
    f->room_addr = addr + len + gap;
    put_le32(f->buf + f->fill - 4U, len + gap + f->room);
}

/* 0xFF, as in erased flash: the module can be written later. An even number of them leaves the checksum. */
static bool fill_room(rlp_fix_t *f) {
    const uint32_t n = f->room_at + f->room - f->room_in;
    for (uint32_t i = 0; i < n; ++i) {
        f->buf[f->fill++] = 0xFFU;
        if (f->fill == RLP_FIX_BUF) {
            scan(f, f->fill);
            if (!emit(f, f->fill - RLP_FIX_KEEP)) return false;
        }
    }
    f->added = n;
    return true;
}

/* The number of parts at the start of the app is written long before the table is seen. So one more
 * part always follows: the monitor, or four bytes that the bootloader skips (address 0). */
static bool append_part(rlp_fix_t *f) {
    uint8_t h[8], own[4], touch[8];
    if (f->mon == RLP_MON_ADDED && f->conflict) f->mon = RLP_MON_CONFLICT;
    if (f->mon != RLP_MON_ADDED) {
        if (f->mon == RLP_MON_NONE) f->mon = RLP_MON_ODD_TABLE;
        memset(h, 0, sizeof(h));
        memset(own, 0, sizeof(own));
        h[4] = 4U;
        return append(f, h, 8U, false) && append(f, own, 4U, true);
    }
    put_le32(h, MON_ADDR);
    put_le32(h + 4, f->monitor_len);
    put_le32(own, f->own_user);
    put_le32(touch, f->touch[0]);
    put_le32(touch + 4, f->touch[1]);
    return append(f, h, 8U, false) && append(f, f->monitor, MON_OWN, true) && append(f, own, 4U, true) &&
           append(f, f->monitor + MON_OWN + 4U, MON_TOUCH - MON_OWN - 4U, true) && append(f, touch, 8U, true) &&
           append(f, f->monitor + MON_TOUCH + 8U, f->monitor_len - MON_TOUCH - 8U, true);
}

/* A changed byte must not be matched and changed again: the scan never goes back. */
static void scan(rlp_fix_t *f, uint32_t len) {
    if (f->out_off == 0U && f->scanned == 0U && !f->no_turn && len >= APP_NAME + 10U && needs_turn(f->buf)) f->turn = true;
    for (; f->scanned + SCAN_LEN <= len; ++f->scanned) apply_rules(f, f->buf + f->scanned);
}

void rlp_fix_init(rlp_fix_t *f, bool turn, rlp_fix_write_t write, void *user) {
    memset(f, 0, sizeof(*f));
    f->turn = turn;
    f->write = write;
    f->user = user;
    f->next_hdr = IMG_HDR;
    sha_start(&f->sha_in);
    sha_start(&f->sha_out);
}

void rlp_fix_free(rlp_fix_t *f) {
    sha_free(&f->sha_in);
    sha_free(&f->sha_out);
}

/* Follows the segment headers to know where the code ends. */
static void track(rlp_fix_t *f, uint8_t b) {
    const uint32_t at = f->in_off;
    if (at == 1U) f->segs_left = b;
    if (at == 23U) f->has_hash = b == 1U;
    if (f->end == 0U && at >= f->next_hdr && at < f->next_hdr + 8U) {
        f->hdr[at - f->next_hdr] = b;
        if (at == f->next_hdr + 7U) {
            const uint32_t addr = le32(f->hdr), len = le32(f->hdr + 4);
            if (overlaps(addr, len, 0x400C0000U) || overlaps(addr, len, 0x3FF80000U)) f->conflict = true;
            if (addr < MON_SLOW + MON_SLOW_LEN && addr + len > MON_SLOW) f->conflict = true;
            if (addr == VEC_ADDR && len >= RLP_FIX_VECTORS) f->vec_at = f->next_hdr + 8U + f->added;
            f->next_hdr += 8U + len;
            f->end_of_hdr = true;
            if (f->segs_left > 0U) f->segs_left--;
            if (f->segs_left == 0U) f->end = f->next_hdr;
        }
    }
}

bool rlp_fix_feed(rlp_fix_t *f, const uint8_t *data, size_t len) {
    while (len > 0U) {
        if (f->room_in != 0U && f->added == 0U && f->in_off == f->room_in && !fill_room(f)) return false;
        const uint8_t b = *data;
        const uint32_t sum_at = f->end | 15U; /* The checksum is the last byte of a row of 16 */
        if (f->end != 0U && f->in_off >= f->end) {
            /* The few bytes after the segments, one at a time */
            if (f->in_off <= sum_at) {
                if (f->in_off == f->end) {
                    scan(f, f->fill);
                    if (f->more && !append_part(f)) return false;
                }
                sha_add(&f->sha_in, &b, 1U);
                const uint8_t zero = 0U;
                while (f->more && f->in_off == sum_at && ((f->out_off + f->fill) & 15U) != 15U) {
                    if (!append(f, &zero, 1U, false)) return false;
                }
                const uint8_t v = f->in_off == sum_at ? (uint8_t)(b ^ f->delta) : b;
                /* With one more part the old filling is in the wrong place */
                if ((!f->more || f->in_off == sum_at) && !append(f, &v, 1U, false)) return false;
            } else if (f->has_hash && f->in_off <= sum_at + HASH_LEN) {
                f->orig[f->in_off - sum_at - 1U] = b;
            } else {
                return false;
            }
            f->in_off++;
            data++;
            len--;
            continue;
        }
        /* Up to the end of the segments if it is known, else through the headers byte by byte */
        const bool in_hdr = f->in_off < IMG_HDR || (f->in_off >= f->next_hdr && f->end == 0U);
        uint32_t n = in_hdr ? 1U : (f->end != 0U ? f->end : f->next_hdr) - f->in_off;
        if (n > len) n = (uint32_t)len;
        if (n > RLP_FIX_BUF - f->fill) n = RLP_FIX_BUF - f->fill;
        if (in_hdr) track(f, b);
        sha_add(&f->sha_in, data, n);
        memcpy(f->buf + f->fill, data, n);
        if (f->in_off == 1U && f->monitor && b < IMG_MAX_PARTS) {
            f->more = true;
            f->buf[f->fill] = (uint8_t)(b + 1U);
        }
        f->fill += n;
        if (in_hdr && f->end_of_hdr) {
            f->end_of_hdr = false;
            make_room(f);
        }
        look_for_table(f);
        f->in_off += n;
        data += n;
        len -= n;
        if (f->fill == RLP_FIX_BUF) {
            scan(f, f->fill);
            if (!emit(f, f->fill - keep(f))) return false;
        }
    }
    return true;
}

bool rlp_fix_complete(const rlp_fix_t *f) {
    return f->end != 0U && f->in_off == (f->end | 15U) + 1U + (f->has_hash ? HASH_LEN : 0U);
}

bool rlp_fix_finish(rlp_fix_t *f) {
    if (!rlp_fix_complete(f)) {
        f->damaged = true;
        return true;
    }
    if (!emit(f, f->fill)) return false;
    if (!f->has_hash) return true;
    uint8_t h[HASH_LEN];
    sha_end(&f->sha_in, h);
    f->damaged = memcmp(h, f->orig, sizeof(h)) != 0;
    if (f->damaged) return true;
    sha_end(&f->sha_out, h);
    return f->write(f->user, f->out_off, h, sizeof(h));
}
