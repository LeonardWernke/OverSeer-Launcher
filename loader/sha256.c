/* Small SHA-256 for inputs below 512 MB. */
#include "sha256.h"

#include <string.h>

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void block(sha256_t *s, const uint8_t *p) {
    uint32_t w[16], v[8];
    memcpy(v, s->h, sizeof(v));
    for (int i = 0; i < 64; ++i) {
        uint32_t x;
        if (i < 16) {
            x = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) |
                ((uint32_t)p[4 * i + 2] << 8) | p[4 * i + 3];
        } else {
            const uint32_t a = w[(i + 1) & 15], b = w[(i + 14) & 15];
            x = w[i & 15] + w[(i + 9) & 15] + (ROR(a, 7) ^ ROR(a, 18) ^ (a >> 3)) +
                (ROR(b, 17) ^ ROR(b, 19) ^ (b >> 10));
        }
        w[i & 15] = x;
        const uint32_t t1 = v[7] + (ROR(v[4], 6) ^ ROR(v[4], 11) ^ ROR(v[4], 25)) +
                            ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + x;
        const uint32_t t2 = (ROR(v[0], 2) ^ ROR(v[0], 13) ^ ROR(v[0], 22)) +
                            ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        for (int j = 7; j > 0; --j) v[j] = v[j - 1];
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; ++i) s->h[i] += v[i];
}

void sha256_init(sha256_t *s) {
    static const uint32_t start[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                       0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memcpy(s->h, start, sizeof(start));
    s->len = 0;
}

void sha256_update(sha256_t *s, const uint8_t *data, size_t len) {
    while (len > 0) {
        const size_t at = s->len & 63U;
        if (at == 0 && len >= 64U) {
            block(s, data);
            s->len += 64U;
            data += 64U;
            len -= 64U;
            continue;
        }
        size_t n = 64U - at;
        if (n > len) n = len;
        memcpy(s->buf + at, data, n);
        s->len += (uint32_t)n;
        data += n;
        len -= n;
        if ((s->len & 63U) == 0) block(s, s->buf);
    }
}

void sha256_final(sha256_t *s, uint8_t out[32]) {
    const uint32_t bits = s->len << 3;
    uint8_t c = 0x80U;
    sha256_update(s, &c, 1);
    c = 0;
    while ((s->len & 63U) != 56U) sha256_update(s, &c, 1);
    const uint8_t end[8] = { 0, 0, 0, 0, (uint8_t)(bits >> 24), (uint8_t)(bits >> 16), (uint8_t)(bits >> 8), (uint8_t)bits };
    sha256_update(s, end, 8);
    for (int i = 0; i < 32; ++i) out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}
