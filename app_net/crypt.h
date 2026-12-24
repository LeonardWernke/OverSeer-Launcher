#pragma once
/* ChaCha20-Poly1305 (RFC 8439) without additional data, and HChaCha20 for the key of a session.
 * Written for code in flash: no tables, no library calls. */
#include <stdint.h>

#define TAG 16U

static uint32_t c_rd(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void c_wr(uint8_t *p, uint32_t v) {
    for (uint32_t i = 0; i < 4U; ++i, v >>= 8) p[i] = (uint8_t)v;
}

static void c_quarter(uint32_t *x, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
#define C_STEP(p, q, r, n) do { x[p] += x[q]; x[r] ^= x[p]; x[r] = x[r] << (n) | x[r] >> (32 - (n)); } while (0)
    C_STEP(a, b, d, 16);
    C_STEP(c, d, b, 12);
    C_STEP(a, b, d, 8);
    C_STEP(c, d, b, 7);
#undef C_STEP
}

/* last: the counter and the nonce. x: the state after the 20 rounds, without the final addition */
static void c_rounds(uint32_t x[16], const uint32_t key[8], const uint32_t last[4]) {
    x[0] = 0x61707865U;
    x[1] = 0x3320646EU;
    x[2] = 0x79622D32U;
    x[3] = 0x6B206574U;
    for (uint32_t i = 0; i < 8U; ++i) x[4U + i] = key[i];
    for (uint32_t i = 0; i < 4U; ++i) x[12U + i] = last[i];
    for (uint32_t r = 0; r < 10U; ++r) {
        for (uint32_t i = 0; i < 4U; ++i) c_quarter(x, i, 4U + i, 8U + i, 12U + i);
        for (uint32_t i = 0; i < 4U; ++i) c_quarter(x, i, 4U + ((i + 1U) & 3U), 8U + ((i + 2U) & 3U), 12U + ((i + 3U) & 3U));
    }
}

static void c_block(uint32_t x[16], const uint32_t key[8], const uint32_t last[4]) {
    c_rounds(x, key, last);
    x[0] += 0x61707865U;
    x[1] += 0x3320646EU;
    x[2] += 0x79622D32U;
    x[3] += 0x6B206574U;
    for (uint32_t i = 0; i < 8U; ++i) x[4U + i] += key[i];
    for (uint32_t i = 0; i < 4U; ++i) x[12U + i] += last[i];
}

/* HChaCha20: a key for one session from the long key and 16 random bytes */
static void c_session(uint32_t out[8], const uint32_t key[8], const uint32_t salt[4]) {
    uint32_t x[16];
    c_rounds(x, key, salt);
    for (uint32_t i = 0; i < 4U; ++i) {
        out[i] = x[i];
        out[4U + i] = x[12U + i];
    }
}

static void c_xor(const uint32_t key[8], const uint32_t nonce[3], uint8_t *d, uint32_t n) {
    uint32_t last[4] = { 1, nonce[0], nonce[1], nonce[2] }, x[16];
    for (uint32_t i = 0; i < n; ++i) {
        if ((i & 63U) == 0U) {
            c_block(x, key, last);
            last[0]++;
        }
        d[i] ^= (uint8_t)(x[(i & 63U) >> 2] >> ((i & 3U) * 8U));
    }
}

/* One block into the Poly1305 sum h, in five parts of 26 bits */
static void c_mix(uint32_t h[5], const uint32_t r[5], const uint8_t b[16]) {
    h[0] += c_rd(b) & 0x3FFFFFFU;
    h[1] += c_rd(b + 3) >> 2 & 0x3FFFFFFU;
    h[2] += c_rd(b + 6) >> 4 & 0x3FFFFFFU;
    h[3] += c_rd(b + 9) >> 6;
    h[4] += c_rd(b + 12) >> 8 | 1U << 24;
    uint32_t t[5], carry = 0;
    for (uint32_t i = 0; i < 5U; ++i) {
        uint64_t sum = carry;
        for (uint32_t k = 0; k < 5U; ++k) sum += (uint64_t)h[k] * (k <= i ? r[i - k] : 5U * r[5U + i - k]);
        t[i] = (uint32_t)sum & 0x3FFFFFFU;
        carry = (uint32_t)(sum >> 26);
    }
    t[0] += carry * 5U;
    t[1] += t[0] >> 26;
    t[0] &= 0x3FFFFFFU;
    for (uint32_t i = 0; i < 5U; ++i) h[i] = t[i];
}

/* The tag of n encrypted bytes */
static void c_tag(const uint32_t key[8], const uint32_t nonce[3], const uint8_t *d, uint32_t n, uint8_t tag[TAG]) {
    const uint32_t first[4] = { 0, nonce[0], nonce[1], nonce[2] };
    uint32_t x[16], r[5], h[5], g[5];
    uint8_t b[16];
    c_block(x, key, first);
    r[0] = x[0] & 0x3FFFFFFU;
    r[1] = (x[0] >> 26 | x[1] << 6) & 0x3FFFF03U;
    r[2] = (x[1] >> 20 | x[2] << 12) & 0x3FFC0FFU;
    r[3] = (x[2] >> 14 | x[3] << 18) & 0x3F03FFFU;
    r[4] = x[3] >> 8 & 0x00FFFFFU;
    for (uint32_t i = 0; i < 5U; ++i) h[i] = 0;
    for (uint32_t at = 0; at < n; at += 16U) {
        for (uint32_t i = 0; i < 16U; ++i) b[i] = at + i < n ? d[at + i] : 0;
        c_mix(h, r, b);
    }
    for (uint32_t i = 0; i < 16U; ++i) b[i] = 0;
    c_wr(b + 8, n);
    c_mix(h, r, b);
    /* Whole carries, then minus 2^130 - 5 if the sum is not smaller */
    uint32_t carry = 0;
    for (uint32_t i = 1; i < 10U; ++i) {
        const uint32_t k = i % 5U;
        h[k] += carry;
        carry = h[k] >> 26;
        h[k] &= 0x3FFFFFFU;
        if (k == 4U) carry *= 5U;
    }
    h[0] += carry;
    carry = 5;
    for (uint32_t i = 0; i < 5U; ++i) {
        g[i] = h[i] + carry;
        carry = g[i] >> 26;
        g[i] &= 0x3FFFFFFU;
    }
    const uint32_t use = 0U - carry; /* All ones: take g */
    for (uint32_t i = 0; i < 5U; ++i) h[i] = (h[i] & ~use) | (g[i] & use);
    const uint32_t w[4] = { h[0] | h[1] << 26, h[1] >> 6 | h[2] << 20, h[2] >> 12 | h[3] << 14, h[3] >> 18 | h[4] << 8 };
    uint32_t over = 0;
    for (uint32_t i = 0; i < 4U; ++i) {
        const uint32_t a = w[i] + over, s = a + x[4U + i];
        over = (uint32_t)(a < over) | (uint32_t)(s < a);
        c_wr(tag + 4U * i, s);
    }
}
