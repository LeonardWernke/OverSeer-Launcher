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
            const uint32_t len = (uint32_t)f->hdr[4] | ((uint32_t)f->hdr[5] << 8) | ((uint32_t)f->hdr[6] << 16) |
                                 ((uint32_t)f->hdr[7] << 24);
            f->next_hdr += 8U + len;
            if (f->segs_left > 0U) f->segs_left--;
            if (f->segs_left == 0U) f->end = f->next_hdr;
        }
    }
}

bool rlp_fix_feed(rlp_fix_t *f, const uint8_t *data, size_t len) {
    while (len > 0U) {
        const uint8_t b = *data;
        const uint32_t sum_at = f->end | 15U; /* The checksum is the last byte of a row of 16 */
        if (f->end != 0U && f->in_off >= f->end) {
            /* The few bytes after the segments, one at a time */
            if (f->in_off <= sum_at) {
                if (f->in_off == f->end) scan(f, f->fill);
                sha_add(&f->sha_in, &b, 1U);
                f->buf[f->fill++] = f->in_off == sum_at ? (uint8_t)(b ^ f->delta) : b;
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
        f->fill += n;
        f->in_off += n;
        data += n;
        len -= n;
        if (f->fill == RLP_FIX_BUF) {
            scan(f, f->fill);
            if (!emit(f, f->fill - RLP_FIX_KEEP)) return false;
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
