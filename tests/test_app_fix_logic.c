/* PC test of the display fixes. With file names as arguments it also checks real app files:
 * test_app_fix app.bin [offset] prints what was changed and writes app.bin.fixed when asked. */
#include "app_manager/app_fix_logic.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint8_t *p; uint32_t len; uint32_t cap; } out_t;

static bool store(void *user, uint32_t off, const uint8_t *data, size_t len) {
    out_t *o = user;
    assert(off == o->len && off + len <= o->cap);
    memcpy(o->p + off, data, len);
    o->len += (uint32_t)len;
    return true;
}

static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

/* Length of an image, and whether checksum and hash are right */
static uint32_t check_image(const uint8_t *d, bool *ok) {
    uint32_t at = 24U;
    uint8_t sum = 0xEFU;
    for (int i = 0; i < d[1]; ++i) {
        const uint32_t n = rd32(d + at + 4U);
        for (uint32_t k = 0; k < n; ++k) sum ^= d[at + 8U + k];
        at += 8U + n;
    }
    at |= 15U;
    *ok = d[at] == sum;
    at++;
    if (d[23] == 1U) {
        sha256_t s;
        uint8_t h[32];
        sha256_init(&s);
        sha256_update(&s, d, at);
        sha256_final(&s, h);
        *ok = *ok && memcmp(h, d + at, 32) == 0;
        at += 32U;
    }
    return at;
}

/* Two segments with the given bytes at the end of the first and the start of the second */
static uint32_t make(uint8_t *d, uint32_t n1, const uint8_t *code, uint32_t code_len, uint32_t code_at) {
    memset(d, 0, 24);
    d[0] = 0xE9;
    d[1] = 2;
    d[23] = 1;
    uint32_t at = 24U;
    for (int s = 0; s < 2; ++s) {
        const uint32_t n = s == 0 ? n1 : 4000U;
        memset(d + at, 0, 8);
        d[at + 4] = (uint8_t)n;
        d[at + 5] = (uint8_t)(n >> 8);
        for (uint32_t i = 0; i < n; ++i) d[at + 8U + i] = (uint8_t)(i * 7U + 0x11U);
        if (s == 0) memcpy(d + at + 8U + code_at, code, code_len);
        at += 8U + n;
    }
    uint8_t sum = 0xEFU;
    for (uint32_t i = 0; i < n1; ++i) sum ^= d[32U + i];
    for (uint32_t i = 0; i < 4000U; ++i) sum ^= d[32U + n1 + 8U + i];
    while ((at & 15U) != 15U) d[at++] = 0;
    d[at++] = sum;
    sha256_t s;
    sha256_init(&s);
    sha256_update(&s, d, at);
    sha256_final(&s, d + at);
    return at + 32U;
}

static void run(const uint8_t *in, uint32_t len, bool turn, uint32_t step, rlp_fix_t *f, out_t *o) {
    o->len = 0;
    rlp_fix_init(f, turn, store, o);
    for (uint32_t i = 0; i < len; i += step) assert(rlp_fix_feed(f, in + i, len - i < step ? len - i : step));
    assert(rlp_fix_finish(f));
    rlp_fix_free(f);
}

static const uint8_t SIZE[] = { 0x82,0xa0,0xf0, 0x89,0xa1, 0x82,0xa1,0x40, 0x89,0xb1, 0x0c,0x17, 0x72,0x41,0x38 };
static const uint8_t SIZE_NO_SWAP[] = { 0x82,0xa0,0xf0, 0x89,0x81, 0x82,0xa1,0x40, 0x89,0x91, 0x0c,0x16, 0x62,0x41,0x31 };
static const uint8_t TAB_GFX[] = { 0xb6,0x06,0x03,0x08,0x82,0x27,0x07,0xf2,0x00 };
static const uint8_t TAB_LGFX[] = { 0xb6,0x03,0x08,0xc2,0x27 };
static const uint8_t TAB_IDF[] = { 0x08,0x82,0x27,0x00,0x07,0x00,0x00,0x00 };
static const uint8_t CODE_TFT[] = { 0xb2,0xa0,0xb6, 0xad,0x02, 0x25,0xe5,0xff, 0x0c,0x8b, 0xad,0x02, 0xa5,0xe5,0xff, 0xb2,0xa0,0x82 };

int main(int argc, char **argv) {
    static rlp_fix_t f;
    if (argc > 1) {
        FILE *fp = fopen(argv[1], "rb");
        const long off = argc > 2 ? strtol(argv[2], NULL, 0) : 0;
        assert(fp);
        fseek(fp, 0, SEEK_END);
        const long size = ftell(fp) - off;
        uint8_t *d = calloc(1, (size_t)size + 64U);
        fseek(fp, off, SEEK_SET);
        assert(fread(d, 1, (size_t)size, fp) == (size_t)size);
        fclose(fp);
        bool ok;
        const uint32_t len = check_image(d, &ok);
        assert(ok && len <= (uint32_t)size);
        out_t o = { malloc(len), 0, len };
        for (int turn = 0; turn < 2; ++turn) {
            run(d, len, turn, 4096, &f, &o);
            assert(o.len == len && !f.damaged && check_image(o.p, &ok) == len && ok);
            uint32_t diff = 0;
            for (uint32_t i = 0; i + 32U < len; ++i) diff += d[i] != o.p[i];
            printf("%s size=%u turn=%u bytes=%u; ", turn ? "turned" : "normal", f.sized, f.turned, (unsigned)diff);
        }
        printf("\n");
        if (argc > 3) {
            run(d, len, false, 4096, &f, &o);
            fp = fopen(argv[3], "wb");
            fwrite(o.p, 1, len, fp);
            fclose(fp);
        }
        return 0;
    }

    static uint8_t in[16384], buf[16384];
    out_t o = { buf, 0, sizeof(buf) };
    /* Tactility 0.7 is turned without being asked, other versions and apps are not */
    const struct { const char *ver, *name; uint8_t turned; } who[] = {
        { "0.7.0", "Tactility", 1 }, { "0.8.0", "Tactility", 0 }, { "0.7.0", "Tactility2", 0 }, { "0.7.0", "other", 0 },
    };
    for (size_t k = 0; k < sizeof(who) / sizeof(who[0]); ++k) {
        for (uint32_t step = 1; step <= 4096U; step *= 8U) {
            uint8_t head[256] = { 0 };
            strcpy((char *)head, who[k].ver);
            strcpy((char *)head + 0x20, who[k].name);
            memcpy(head + 0x80, TAB_IDF, sizeof(TAB_IDF));
            const uint32_t len = make(in, 4000U, head, sizeof(head), 0x30U - 32U);
            bool ok;
            run(in, len, false, step, &f, &o);
            assert(f.turned == who[k].turned && !f.damaged && o.len == len);
            assert(check_image(buf, &ok) == len && ok);
        }
    }
    const struct { const uint8_t *c; uint32_t n; uint8_t sized, turned; } t[] = {
        { SIZE, sizeof(SIZE), 1, 0 }, { SIZE_NO_SWAP, sizeof(SIZE_NO_SWAP), 0, 0 },
        { TAB_GFX, sizeof(TAB_GFX), 0, 1 }, { TAB_LGFX, sizeof(TAB_LGFX), 0, 1 },
        { TAB_IDF, sizeof(TAB_IDF), 0, 1 }, { CODE_TFT, sizeof(CODE_TFT), 0, 1 },
    };
    for (size_t k = 0; k < sizeof(t) / sizeof(t[0]); ++k) {
        for (uint32_t at = 1960; at < 2060; ++at) { /* Across the block border at 2048 */
            const uint32_t len = make(in, 4096U + 4U * (at % 4U), t[k].c, t[k].n, at);
            for (int turn = 0; turn < 2; ++turn) {
                const uint32_t step = at % 3U == 0U ? 1U : at % 3U == 1U ? 1000U : 5000U;
                run(in, len, turn, step, &f, &o);
                bool ok;
                assert(!f.damaged && o.len == len);
                assert(check_image(buf, &ok) == len && ok);
                assert(f.sized == t[k].sized && f.turned == (turn ? t[k].turned : 0));
                if (f.sized == 0 && f.turned == 0) assert(memcmp(in, buf, len) == 0);
            }
        }
    }
    /* A copy of an installed app is right already: its picture is not turned back */
    {
        uint8_t head[256] = { 0 };
        strcpy((char *)head, "0.7.0");
        strcpy((char *)head + 0x20, "Tactility");
        memcpy(head + 0x80, TAB_IDF, sizeof(TAB_IDF));
        const uint32_t n = make(in, 4000U, head, sizeof(head), 0x30U - 32U);
        o.len = 0;
        rlp_fix_init(&f, false, store, &o);
        f.no_turn = true;
        assert(rlp_fix_feed(&f, in, n) && rlp_fix_complete(&f) && rlp_fix_finish(&f));
        assert(f.turned == 0 && !f.damaged && o.len == n && memcmp(in, buf, n) == 0);
        rlp_fix_free(&f);
    }
    /* What the size rule writes: 320 first, then 240 */
    uint32_t len = make(in, 4096, SIZE, sizeof(SIZE), 100);
    run(in, len, false, 777, &f, &o);
    assert(buf[133] == 0xA1 && buf[134] == 0x40 && buf[138] == 0xA0 && buf[139] == 240);
    /* At the very end of the last segment */
    len = make(in, 4096, TAB_GFX, sizeof(TAB_GFX), 4096 - sizeof(TAB_GFX));
    run(in, len, true, 512, &f, &o);
    assert(f.turned == 1);
    /* Damaged and short files are found */
    in[3000] ^= 1U;
    run(in, len, true, 512, &f, &o);
    assert(f.damaged);
    in[3000] ^= 1U;
    run(in, len - 5U, true, 512, &f, &o);
    assert(f.damaged);
    /* Radio marks: counted always, changed only on request, and never two alike */
    static const uint8_t WIFI[4] = { 0x4F, 0x3F, 0x2F, 0x1F }, BT[4] = { 0xAD, 0xBE, 0xDE, 0xFA };
    for (uint8_t block = 0; block < 4U; ++block) {
        for (uint32_t second = 2000; second < 2100; ++second) { /* Across the block border */
            uint8_t body[3000];
            memset(body, 0x11, sizeof(body));
            memcpy(body + 500, WIFI, 4);
            memcpy(body + second, WIFI, 4);
            memcpy(body + 700, BT, 4);
            memcpy(body + 2500, BT, 4);
            len = make(in, 4096, body, sizeof(body), 100);
            rlp_fix_init(&f, false, store, &o);
            f.block = block;
            o.len = 0;
            assert(rlp_fix_feed(&f, in, len) && rlp_fix_complete(&f) && rlp_fix_finish(&f));
            bool ok;
            assert(!f.damaged && rlp_fix_blocked(&f) && f.wifi == 2 && f.bt == 2);
            assert(check_image(buf, &ok) == len && ok);
            const uint8_t *q = buf + 132;
            const bool w = (block & RLP_RADIO_WIFI) != 0, b = (block & RLP_RADIO_BT) != 0;
            assert((memcmp(q + 500, q + second, 4) != 0) == w && (memcmp(q + 500, WIFI, 4) != 0) == w);
            assert((memcmp(q + 700, q + 2500, 4) != 0) == b && (memcmp(q + 700, BT, 4) != 0) == b);
            rlp_fix_free(&f);
        }
    }
    /* One copy only: the caller must refuse the app */
    len = make(in, 4096, WIFI, 4, 100);
    rlp_fix_init(&f, false, store, &o);
    f.block = RLP_RADIO_WIFI;
    o.len = 0;
    assert(rlp_fix_feed(&f, in, len) && rlp_fix_finish(&f) && !rlp_fix_blocked(&f));
    f.block = RLP_RADIO_BT;
    assert(rlp_fix_blocked(&f));
    printf("PASS app fix logic\n");
    return 0;
}
