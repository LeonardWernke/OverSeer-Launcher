/* Live screen: whatever is packed comes out the same, and no touch is lost or gets stuck. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "web_ui/live_logic.h"

static int s_bad;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); s_bad++; } } while (0)

/* The same steps as in the web page */
static size_t unpack(const uint8_t *in, size_t len, uint8_t *px, size_t max_n) {
    size_t i = 0, n = 0;
    while (i < len) {
        const unsigned c = in[i++];
        const unsigned cnt = c < 128U ? c + 1U : c - 127U;
        for (unsigned k = 0; k < cnt; ++k) {
            const size_t from = c < 128U ? i : i + k * 2U;
            if (n >= max_n || from + 2U > len) return 0;
            px[n * 2U] = in[from];
            px[n * 2U + 1U] = in[from + 1U];
            n++;
        }
        i += c < 128U ? 2U : cnt * 2U;
    }
    return n;
}

static void push(rlp_live_input_t *q, int type, int x, int key) {
    const rlp_live_ev_t e = { .type = (uint8_t)type, .key = (uint8_t)key, .x = (int16_t)x, .y = 5 };
    rlp_live_push(q, &e);
}

int main(void) {
    enum { N = 480 * 8 };
    static uint8_t px[N * 2], out[RLP_LIVE_PACK_MAX(N)], back[N * 2];

    /* From one colour to pure noise, and every small length */
    srand(1);
    for (int round = 0; round < 3000; ++round) {
        const size_t n = round < 400 ? (size_t)round + 1U : N;
        const int spread = 1 + round % 40;
        for (size_t i = 0; i < n; ++i) {
            const bool repeat = i > 0U && rand() % spread != 0;
            px[i * 2U] = repeat ? px[i * 2U - 2U] : (uint8_t)rand();
            px[i * 2U + 1U] = repeat ? px[i * 2U - 1U] : (uint8_t)(rand() % 3);
        }
        const size_t len = rlp_live_pack(px, n, out, RLP_LIVE_PACK_MAX(n));
        CHECK(len > 0U && unpack(out, len, back, N) == n && memcmp(px, back, n * 2U) == 0);
        if (len > 1U) CHECK(rlp_live_pack(px, n, out, len - 1U) == 0U);
    }
    for (size_t i = 0; i < sizeof(px); ++i) px[i] = (uint8_t)rand();
    CHECK(rlp_live_pack(px, N, out, sizeof(out)) > 0U);
    memset(px, 7, sizeof(px));
    CHECK(rlp_live_pack(px, N, out, sizeof(out)) == N / 128U * 3U);

    CHECK(rlp_live_all(240) == (1ULL << 30) - 1U && rlp_live_all(480) == (1ULL << 60) - 1U);
    CHECK(rlp_live_bands(0, 7) == 1U && rlp_live_bands(7, 8) == 3U && rlp_live_bands(232, 239) == 1ULL << 29);
    CHECK(rlp_live_bands(-5, 3) == 1U && rlp_live_bands(-5, -1) == 0U && rlp_live_bands(0, 239) == rlp_live_all(240));

    /* A click that arrives at once is still seen as down, then up */
    static rlp_live_input_t q;
    push(&q, RLP_LIVE_EV_DOWN, 10, 0);
    push(&q, RLP_LIVE_EV_UP, 10, 0);
    rlp_live_step(&q, 0);
    CHECK(q.down && q.x == 10);
    rlp_live_step(&q, 30);
    CHECK(!q.down && q.count == 0U);

    /* A drag starts at its start and catches up */
    for (int i = 0; i < 20; ++i) push(&q, RLP_LIVE_EV_DOWN, 100 + i, 0);
    push(&q, RLP_LIVE_EV_UP, 119, 0);
    rlp_live_step(&q, 60);
    CHECK(q.down && q.x == 100);
    rlp_live_step(&q, 90);
    CHECK(q.down && q.x == 119);
    rlp_live_step(&q, 120);
    CHECK(!q.down);

    /* Keys wait for the touch before them */
    push(&q, RLP_LIVE_EV_DOWN, 1, 0);
    push(&q, RLP_LIVE_EV_UP, 1, 0);
    push(&q, RLP_LIVE_EV_KEY, 0, 'a');
    push(&q, RLP_LIVE_EV_KEY, 0, 'b');
    CHECK(rlp_live_next_key(&q) == 0U);
    rlp_live_step(&q, 0);
    CHECK(rlp_live_next_key(&q) == 0U);
    rlp_live_step(&q, 30);
    CHECK(rlp_live_next_key(&q) == 'a' && rlp_live_next_key(&q) == 'b' && rlp_live_next_key(&q) == 0U);

    /* The page went away with the button down */
    push(&q, RLP_LIVE_EV_DOWN, 1, 0);
    rlp_live_step(&q, 1000);
    rlp_live_step(&q, 3900);
    CHECK(q.down);
    rlp_live_step(&q, 4100);
    CHECK(!q.down);

    /* Too much at once: the touch still ends */
    for (int i = 0; i < 200; ++i) push(&q, RLP_LIVE_EV_DOWN, i, 0);
    push(&q, RLP_LIVE_EV_UP, 1, 0);
    for (int i = 0; i < 100 && q.count > 0U; ++i) rlp_live_step(&q, 0);
    CHECK(!q.down && q.count == 0U);

    CHECK(rlp_live_key_ok('a') && rlp_live_key_ok(8) && !rlp_live_key_ok(0) && !rlp_live_key_ok(300) && !rlp_live_key_ok(127));

    printf(s_bad ? "%d problems\n" : "PASS live screen\n", s_bad);
    return s_bad != 0;
}
