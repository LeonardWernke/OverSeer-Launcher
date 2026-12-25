/* PC test of the search for functions in finished apps. Without arguments: made-up code.
 * test_app_net app.bin prints what it finds in a real app. */
#include "app_manager/app_net_logic.c"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static uint32_t rnd(void) {
    static uint32_t x = 2463534242U;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return x;
}

static uint64_t walked(const uint8_t *code, uint32_t len, uint32_t addr, uint32_t count, uint32_t *calls) {
    app_t a = { .n = 1, .s = { { addr, len, code } } };
    return walk(&a, &a.s[0], 0, count, calls);
}

int main(int argc, char **argv) {
    if (argc > 1) {
        FILE *f = fopen(argv[1], "rb");
        assert(f);
        fseek(f, 0, SEEK_END);
        uint32_t len = (uint32_t)ftell(f);
        rewind(f);
        uint8_t *d = malloc(len);
        assert(d && fread(d, 1, len, f) == len);
        fclose(f);
        const uint32_t at = len > 0x10000U && d[0] != 0xE9U ? 0x10000U : 0U;
        /* A whole flash image: the app is behind bootloader and table */
        const uint32_t skip = len > 0x10100U && rd32(d + 0x20) != 0xABCD5432U ? 0x10000U : at;
        net_found_t r;
        const net_err_t e = rlp_net_find(d + skip, len - skip, &r);
        printf("%d %u", (int)e, r.missing);
        if (e == NET_OK) {
            for (int i = 0; i < NET_FN_NEEDED; ++i) printf(" %x", r.fn[i]);
            printf(" %x", r.pointer_at);
        }
        puts("");
        free(d);
        return 0;
    }
    /* entry a1,32 / mov.n a7,a2 / call8 / j over a byte of filling / retw.n */
    const uint8_t one[] = { 0x36, 0x41, 0x00, 0x7D, 0x02, 0x65, 0x00, 0x00, 0x06, 0x00, 0x00, 0xAA, 0x1D, 0xF0, 0, 0 };
    /* The same with the wide form of the move, another target and more filling */
    const uint8_t two[] = { 0x36, 0x41, 0x00, 0x20, 0x72, 0x20, 0x65, 0x01, 0x00, 0x46, 0x00, 0x00, 0x11, 0x22, 0x1D, 0xF0, 0, 0 };
    uint32_t c1[MAX_CALLS] = { 0 }, c2[MAX_CALLS] = { 0 };
    const uint64_t h = walked(one, sizeof(one), 0x400D0020U, 5, c1);
    assert(h != 0U && h == walked(two, sizeof(two), 0x40100000U, 5, c2));
    assert(c1[0] == 0x400D002CU && c2[0] == 0x4010001CU);
    assert(walked(one, sizeof(one), 0x400D0020U, 6, NULL) == 0U);        /* It ends sooner */
    uint8_t other[sizeof(one)];
    memcpy(other, one, sizeof(one));
    other[4] = 0x03;                                                     /* mov.n a7,a3 */
    assert(walked(other, sizeof(other), 0x400D0020U, 5, NULL) != h);
    /* A long call: l32r a8 / callx8 a8 counts like call8 and is followed */
    uint8_t far[24] = { 0x78, 0x56, 0x0E, 0x40, 0x36, 0x41, 0x00, 0x7D, 0x02, 0x81, 0xFD, 0xFF, 0xE0, 0x08, 0x00, 0x06, 0x00, 0x00, 0xAA, 0x1D, 0xF0 };
    app_t a = { .n = 1, .s = { { 0x400D0000U, sizeof(far), far } } };
    memset(c1, 0, sizeof(c1));
    assert(walk(&a, &a.s[0], 4, 5, c1) == h && c1[0] == 0x400E5678U);

    /* No app, an app of an unknown version, and damaged ones: an answer, and never a read behind the end */
    enum { LEN = 6000 };
    net_found_t r;
    for (uint32_t round = 0; round < 3000U; ++round) {
        uint8_t *d = malloc(LEN);
        assert(d);
        for (uint32_t i = 0; i < LEN; ++i) d[i] = (uint8_t)(rnd() % 7U == 0U ? 0x36U : rnd());
        d[0] = 0xE9;
        d[1] = 2;
        const uint32_t n0 = 300, n1 = LEN - 24 - 16 - n0;
        const uint32_t h0[2] = { 0x3F400020U, n0 }, h1[2] = { 0x400D0020U, round % 5U == 0U ? rnd() : n1 };
        memcpy(d + 24, h0, 8);
        memcpy(d + 32 + n0, h1, 8);
        memcpy(d + 32, "\x32\x54\xCD\xAB", 4);
        memcpy(d + 32 + 112, round % 4U ? "v4.4.7-dirty" : "v4.4.71", 13);
        const net_err_t e = rlp_net_find(d, LEN, &r);
        assert(e != NET_OK && (round % 5U == 0U || e == (round % 4U ? NET_NO_FUNCTION : NET_NO_VERSION)));
        free(d);
    }
    assert(rlp_net_find((const uint8_t *)"no app", 6, &r) == NET_BAD_IMAGE);

    /* The module: addresses move with it, and the key can be read again */
    static uint32_t m1[sizeof(k_net_image) / 4U], m2[sizeof(k_net_image) / 4U];
    for (uint32_t i = 0; i < NET_FN_ALL; ++i) r.fn[i] = 0x40100000U + i * 4U;
    const char *const key = "0123456789abcdefghij-_";
    memcpy(m1, k_net_image, sizeof(m1));
    memcpy(m2, k_net_image, sizeof(m2));
    rlp_net_build(m1, &r, NET_BASE, 0x3FF81500U, key);
    rlp_net_build(m2, &r, NET_BASE + 0x54320U, 0x3FF81500U, key);
    uint32_t moved = 0;
    for (uint32_t i = 0; i < sizeof(m1) / 4U; ++i) {
        assert(m2[i] == m1[i] || m2[i] == m1[i] + 0x54320U);
        moved += m2[i] != m1[i];
    }
    assert(moved == sizeof(k_net_moves) / sizeof(k_net_moves[0]));
    assert(m2[NET_AT_ENTRY] == k_net_image[NET_AT_ENTRY] + 0x54320U && rlp_net_entry(m2) == m2[NET_AT_ENTRY] && m1[NET_AT_BOX] == 0x3FF81500U && m1[NET_AT_FN + NET_FN_FCNTL] == r.fn[NET_FN_FCNTL]);
    char back[NET_KEY_LEN + 1U];
    assert(rlp_net_key_of((const uint8_t *)m2, back) && strcmp(back, key) == 0);
    memset(m2, 0xFF, sizeof(m2));                                        /* The room without a module */
    assert(!rlp_net_key_of((const uint8_t *)m2, back));
    puts("app net: all tests passed");
    return 0;
}
