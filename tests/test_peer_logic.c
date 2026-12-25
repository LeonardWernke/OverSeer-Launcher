/* PC test: board to board. The picture is packed by the code of the other board. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "network_manager/peer_logic.h"
#include "web_ui/live_logic.h"

static int s_bad;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); ++s_bad; } } while (0)

#define W 320U
#define H 240U
static uint8_t s_pic[W * H * 2U], s_got[W * H * 2U], s_out[W * 8U * 2U];
static uint8_t s_msg[W * H * 3U];

static size_t message(void) {
    const uint8_t head[8] = { 0, 2, W & 255U, W >> 8, H & 255U, H >> 8 };
    memcpy(s_msg, head, 8);
    size_t n = 8;
    for (unsigned b = 0; b < H / 8U; ++b) {
        const size_t l = rlp_live_pack(s_pic + b * W * 16U, W * 8U, s_msg + n + 4U, sizeof(s_msg) - n - 4U);
        s_msg[n] = (uint8_t)b;
        s_msg[n + 1U] = 8;
        s_msg[n + 2U] = (uint8_t)l;
        s_msg[n + 3U] = (uint8_t)(l >> 8);
        n += 4U + l;
    }
    return n;
}

/* Pieces of any size. False: refused. */
static bool take(const uint8_t *m, size_t n, unsigned piece) {
    rlp_peer_dec_t d;
    rlp_peerl_begin(&d, s_out, sizeof(s_out));
    memset(s_got, 0xEE, sizeof(s_got));
    while (n > 0U) {
        size_t p = piece ? piece : 1U + (size_t)rand() % 700U;
        if (p > n) p = n;
        for (size_t at = 0; at < p;) {
            bool full;
            at += rlp_peerl_feed(&d, m + at, p - at, &full);
            if (d.bad) return false;
            if (full) memcpy(s_got + (size_t)rlp_peerl_y(&d) * W * 2U, s_out, (size_t)d.band[1] * W * 2U);
        }
        m += p;
        n -= p;
    }
    return !d.in_band && d.got == 8U && rlp_peerl_w(&d) == W && rlp_peerl_h(&d) == H;
}

int main(void) {
    char h[RLP_PEER_HOST_MAX], o[200];
    CHECK(rlp_peerl_host("192.168.1.20", h) && !strcmp(h, "192.168.1.20"));
    CHECK(rlp_peerl_host(" https://10.8.0.5/ ", h) && !strcmp(h, "10.8.0.5"));
    CHECK(rlp_peerl_host("board.lan", h));
    CHECK(!rlp_peerl_host("", h) && !rlp_peerl_host("a b", h) && !rlp_peerl_host("a/b", h) && !rlp_peerl_host("a@b", h) &&
          !rlp_peerl_host("http://a", h) && !rlp_peerl_host("a:80", h) && !rlp_peerl_host("a\r\nX: y", h));
    memset(o, 'a', 100);
    o[100] = '\0';
    CHECK(!rlp_peerl_host(o, h));

    CHECK(rlp_peerl_put_path("My file&x=1.bin", o, sizeof(o)) && !strcmp(o, "/api/fs/put?new=1&path=/sdcard/My%20file%26x%3D1.bin"));
    CHECK(rlp_peerl_put_path("\xC3\xA4", o, sizeof(o)) && strstr(o, "%C3%A4"));
    CHECK(!rlp_peerl_put_path("abcdefghij", o, 40) && !rlp_peerl_put_path("", o, sizeof(o)));

    CHECK(rlp_peerl_hex("{\"ok\":true,\"token\":\"0af9\",\"csrf\":\"77\"}", "csrf", o, sizeof(o)) && !strcmp(o, "77"));
    CHECK(rlp_peerl_hex("{\"token\":\"0af9\"}", "token", o, sizeof(o)) && !strcmp(o, "0af9"));
    CHECK(!rlp_peerl_hex("{\"token\":\"0a\\r\\n\"}", "token", o, sizeof(o)) && !rlp_peerl_hex("{}", "token", o, sizeof(o)));
    CHECK(!rlp_peerl_hex("{\"token\":\"123456\"}", "token", o, 4) && !rlp_peerl_hex("{\"token\":\"\"}", "token", o, 9));

    for (int kind = 0; kind < 3; ++kind) {
        for (size_t i = 0; i < sizeof(s_pic); ++i) {
            s_pic[i] = (uint8_t)(kind == 0 ? 0x5A : kind == 1 ? rand() : (rand() % 40 ? (i ? s_pic[i - 1U] : 0) : rand()));
        }
        const size_t n = message();
        CHECK(take(s_msg, n, 1) && !memcmp(s_pic, s_got, sizeof(s_pic)));
        CHECK(take(s_msg, n, 0) && !memcmp(s_pic, s_got, sizeof(s_pic)));
        CHECK(take(s_msg, n, 100000) && !memcmp(s_pic, s_got, sizeof(s_pic)));
        CHECK(!take(s_msg, n - 1U, 0)); /* Cut off */
    }
    /* Broken answers never write outside. The buffer has the exact size and the sanitizer watches. */
    for (int i = 0; i < 20000; ++i) {
        const size_t n = 200U + (size_t)rand() % 3000U;
        uint8_t m[3300];
        memcpy(m, s_msg, n);
        for (int k = 0; k < 4; ++k) m[(size_t)rand() % (k ? n : 13U)] = (uint8_t)rand();
        rlp_peer_dec_t d;
        uint8_t *out = malloc(W * 16U);
        rlp_peerl_begin(&d, out, W * 16U);
        for (size_t at = 0; at < n && !d.bad;) {
            bool full;
            at += rlp_peerl_feed(&d, m + at, n - at, &full);
            if (full) CHECK((unsigned)rlp_peerl_y(&d) + d.band[1] <= rlp_peerl_h(&d));
        }
        free(out);
    }

    rlp_peer_fit_t f = rlp_peerl_fit(320, 240, 320, 240);
    CHECK(f.x == 0 && f.y == 0 && f.w == 320 && f.h == 240);
    f = rlp_peerl_fit(240, 320, 320, 240);
    CHECK(f.w == 180 && f.h == 240 && f.x == 70 && f.y == 0);
    f = rlp_peerl_fit(480, 320, 320, 240);
    CHECK(f.w == 320 && f.h == 213 && f.y == 13);

    printf(s_bad ? "%d FAILED\n" : "peer_logic: all tests passed\n", s_bad);
    return s_bad != 0;
}
