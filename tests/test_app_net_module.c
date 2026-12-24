/* The module that runs inside apps (app_net/module.c): requests of others must not stop the picture. */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
static unsigned s_random;
#define RANDOM() (0x03020100U + 0x04040404U * s_random++) /* 0, 1, 2... */
static unsigned s_ring[3][241]; /* In the monitor's memory */
#define RING_AT(t) (&s_ring[0][0])
#include "../app_net/module.c"

#define VIEWER 7
static uint32_t s_ms, s_sent, s_gap, s_last;
static uint32_t s_box[6];
#define BOX ((volatile uint32_t *)s_box)
static uint8_t  s_answer[60000];
static uint32_t s_answer_n;
static const char *s_ask;
static uint32_t s_ask_at, s_ask_step; /* 0: silent */
static uint8_t  s_seen[20000000];        /* What the viewer gets */
static int      s_viewer = VIEWER, s_part; /* s_part: the viewer takes only so many bytes at once */
static int      s_slow;               /* The guest takes one byte in so many calls, 0: all at once, -1: never */
static uint32_t s_calls;
static bool     s_closed;

static work_t w;
static uint32_t s_rows;
/* Pixel x of the n-th row: noise, one colour, single pixels, short runs, small steps */
static uint16_t colour(uint32_t n, uint32_t x) {
    const uint32_t v = n % 5U == 0U ? (x + n) * 40503U >> 3 : n % 5U == 1U ? n : n % 5U == 2U ? (x % 7U == n % 7U) * 0xFFFFU
                     : n % 5U == 3U ? x / 3U * 4129U : x / (1U + n % 200U) * 811U;
    return (uint16_t)v;
}
/* The monitor leaves a row in each ms if there is a place */
static void t_delay(uint32_t ms) {
    for (s_ms += ms; ms > 0U; --ms) {
        if (BOX[3] - BOX[4] >= BOX[2]) continue;
        uint32_t *o = s_ring[BOX[3] % BOX[2]];
        const uint32_t n = s_rows++, wide = n / 1000U & 1U;
        o[0] = 'R' | wide << 8 | (n % 240U) << 16;
        for (uint32_t x = 0; x < (wide ? 320U : 240U); ++x) {
            const uint32_t c = colour(n, x);
            uint8_t *p = (uint8_t *)(o + 1) + 3U * x;
            p[0] = (uint8_t)((c >> 8 & 0xF8U) | (n & 7U));  /* The display fills the low bits with anything */
            p[1] = (uint8_t)((c >> 3 & 0xFCU) | (n & 3U));
            p[2] = (uint8_t)((c << 3 & 0xF8U) | (n & 7U));
        }
        BOX[3]++;
    }
}
static int t_recv(int s, void *b, size_t n, int f, void *a, void *l) {
    (void)f; (void)a; (void)l;
    if (s == s_viewer || !s_ask_step || !s_ask[s_ask_at]) return -1;
    size_t k = strlen(s_ask + s_ask_at);
    if (k > s_ask_step) k = s_ask_step;
    if (k > n) k = n;
    memcpy(b, s_ask + s_ask_at, k);
    s_ask_at += (uint32_t)k;
    return (int)k;
}
static int t_send(int s, const void *b, size_t n, int f) {
    (void)f;
    if (s == s_viewer) {
        if (s_part && n > (size_t)s_part) n = (size_t)s_part;
        memcpy(s_seen + s_sent, b, n);
        if (s_ms - s_last > s_gap) s_gap = s_ms - s_last;
        s_last = s_ms;
        s_sent += (uint32_t)n;
        return (int)n;
    }
    if (s_slow < 0 || (s_slow > 0 && ++s_calls % (uint32_t)s_slow)) return -1;
    if (s_slow > 0) n = 1;
    memcpy(s_answer + s_answer_n, b, n);
    s_answer_n += (uint32_t)n;
    return (int)n;
}
static int t_close(int s) { if (s != s_viewer) s_closed = true; return 0; }

const table_t mod_table; /* Only the start of the module needs it */

static void guest(table_t *t, work_t *w, const char *ask, uint32_t step, int slow) {
    s_ask = ask;
    s_ask_at = s_answer_n = s_sent = s_gap = s_calls = 0;
    s_ask_step = step;
    s_slow = slow;
    s_closed = false;
    s_last = s_ms;
    const uint32_t from = s_ms;
    answer(t, w, 8);
    if (s_ms - s_last > s_gap) s_gap = s_ms - s_last;
    printf("  %5u ms, picture %u B, longest pause %u ms, answer %u B\n", s_ms - from, s_sent, s_gap, s_answer_n);
    assert(s_closed && s_ms - from < 40000U);
}

int main(void) {
    table_t t = { .delay = t_delay, .recvfrom = t_recv, .send = t_send, .close = t_close };
    t.box = (void *)s_box;
    memcpy(t.key, "ABCDEFGHIJKLMNOPQRSTUV\0", 24);
    w.viewer = VIEWER;
    BOX[0] = 1;
    BOX[2] = 3U;

    guest(&t, &w, "", 0, 0);                                         /* Connects and says nothing */
    assert(s_sent > 15000U && s_gap <= 10U && w.viewer == VIEWER);
    guest(&t, &w, "GET /nothing HTTP/1.1\r\nHost: x\r\n\r\n", 1, 0);   /* One letter at a time */
    assert(!memcmp(s_answer, "HTTP/1.1 404", 12) && s_gap <= 10U);
    guest(&t, &w, "GET /stream HTTP/1.1\r\nHost: x\r\n\r\n", 500, -1); /* Never takes the answer */
    assert(s_answer_n == 0U && s_gap <= 10U && s_sent > 50000U && w.viewer == VIEWER);
    guest(&t, &w, "GET /stream HTTP/1.1\r\nHost: x\r\n\r\n", 500, 40); /* Takes it one byte at a time */
    assert(s_gap <= 10U && w.viewer == VIEWER);

    /* Nobody gets in without the key, and that does not end the picture either */
    guest(&t, &w, "GET /stream HTTP/1.1\r\nX-Key: ABCDEFGHIJKLMNOPQRSTUV\r\n\r\n", 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 403", 12) && w.viewer == VIEWER && BOX[0] == 1U);
    guest(&t, &w, "POST /key HTTP/1.1\r\nHost: x\r\n\r\n", 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 403", 12) && BOX[5] == 0U);

    /* A session. The proofs are from the page: tests/test_app_net_crypt.js checks them */
#define OPEN "GET /stream HTTP/1.1\r\nX-Key: 00000000f3d893b1e0c354178a0697b384da996ff9\r\n\r\n"
#define WIDE "POST /key HTTP/1.1\r\nx-key: 01000000c05f4e0a86a2665ab84107c98ad0e05e9b\r\n\r\n"
#define DOWN "POST /key HTTP/1.1\r\nX-Key: 0200000095b8ef73f715dfcc739d6811ba2aa50c6c4fe1f1\r\n\r\n" /* 300, 200 */
#define END  "POST /key HTTP/1.1\r\nX-Key: 030000005e285db51c2713f7523e635309b2c82edc\r\n\r\n"
#define ODD  "POST /key HTTP/1.1\r\nX-Key: 04000000bc944a537b1f5e785eb9df94e1ae4ee5810fe258\r\n\r\n" /* A letter where a position belongs */
    guest(&t, &w, OPEN, 500, 0);                                     /* Before the random bytes exist */
    assert(!memcmp(s_answer, "HTTP/1.1 403", 12));
    for (int i = 0; i < 2; ++i) {                                    /* The same bytes until they are used */
        guest(&t, &w, "GET /hello HTTP/1.1\r\nHost: x\r\n\r\n", 500, 0);
        for (uint32_t k = 0; k < 16U; ++k) assert(s_answer[s_answer_n - 16U + k] == k);
    }
    guest(&t, &w, "GET /stream HTTP/1.1\r\nX-Key: 00000000f3d893b1e0c354178a0697b384da996ff8\r\n\r\n", 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 403", 12) && w.viewer == VIEWER);
    s_ask = OPEN;
    s_ask_at = s_answer_n = 0;
    s_ask_step = 7;
    answer(&t, &w, 9);
    assert(w.viewer == 9 && !memcmp(s_answer, "HTTP/1.1 200", 12) && BOX[0] == 1U && BOX[3] == 0U && BOX[5] == 0U);
    s_viewer = 9;
    s_rows = s_sent = 0;
    s_part = 397;
    for (int i = 0; i < 2000; ++i) wait(&t, &w);
    uint32_t at = 0, got = 0, number = 0, rows = 0;
    while (at + 2U <= s_sent) {
        const uint32_t n = s_seen[at] | (uint32_t)s_seen[at + 1U] << 8, nonce[3] = { 2, number++, 0 };
        uint8_t tag[TAG];
        assert(n > 0U && n <= PIECE);
        if (at + 2U + n + TAG > s_sent) break;
        c_tag(w.key, nonce, s_seen + at + 2, n, tag);
        assert(!memcmp(tag, s_seen + at + 2U + n, TAG));
        c_xor(w.key, nonce, s_seen + at + 2, n);
        for (uint32_t i = 0; i < n; ++rows) {                        /* Whole packets */
            const uint8_t *const p = s_seen + at + 2U + i;
            const uint32_t len = p[4] | (uint32_t)p[5] << 8, wide = p[6] & 1U;
            uint32_t a = 0, b = 0, x = 0;
            assert(p[0] == 0xA5U && p[1] == 0x5AU && p[2] == 'R' && p[3] == rows % 240U && wide == (rows / 1000U & 1U));
            for (uint32_t k = 2; k < 6U + len; ++k) b = (b + (a = (a + p[k]) % 255U)) % 255U;
            assert(p[6U + len] == a && p[7U + len] == b);
            for (uint32_t k = 7; k < 6U + len;) {
                const uint32_t c = p[k++], same = c < 128U, count = same ? c + 1U : c - 127U;
                for (uint32_t q = 0; q < count; ++q, ++x) assert((p[k + (same ? 0U : 2U * q)] << 8 | p[k + (same ? 1U : 2U * q + 1U)]) == colour(rows, x));
                k += same ? 2U : 2U * count;
            }
            assert(x == (wide ? 320U : 240U));
            i += 8U + len;
        }
        got += n;
        at += 2U + n + TAG;
    }
    printf("  %u rows, %u B of picture in %u pieces\n", rows, got, number);
    assert(got > 100000U && rows > 1100U);
    s_part = 0;

    guest(&t, &w, OPEN, 500, 0);                                     /* Recorded and sent again: nothing */
    assert(!memcmp(s_answer, "HTTP/1.1 403", 12) && w.viewer == 9);
    guest(&t, &w, WIDE, 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 204", 12) && BOX[5] == 'w');
    BOX[5] = 0;
    guest(&t, &w, WIDE, 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 403", 12) && BOX[5] == 0U);
    guest(&t, &w, DOWN, 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 204", 12) && BOX[5] == 0x96A2AC74U);
    BOX[5] = 0;
    guest(&t, &w, DOWN, 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 403", 12) && BOX[5] == 0U);
    /* Too short, too long, one digit changed, cut off */
    static const uint32_t cut[] = { 1, 2, 5, 6 };
    for (uint32_t i = 0; i < 6U; ++i) {
        char ask[200];
        strcpy(ask, DOWN);
        char *const last = strstr(ask, "\r\n\r\n");
        if (i < 4U) strcpy(last - cut[i], "\r\n\r\n");
        else if (i == 4U) strcpy(last, "00\r\n\r\n");
        else last[-1] ^= 1;
        guest(&t, &w, ask, 500, 0);
        assert(!memcmp(s_answer, "HTTP/1.1 403", 12) && BOX[5] == 0U && w.viewer == 9);
    }
    guest(&t, &w, END, 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 204", 12) && BOX[5] == 'x');
    BOX[5] = 0;
    guest(&t, &w, ODD, 500, 0);
    assert(BOX[5] == 0U);
    guest(&t, &w, "GET /hello HTTP/1.1\r\nHost: x\r\n\r\n", 500, 0);  /* A new session has other bytes */
    assert(s_answer[s_answer_n - 16U] == 16U);
    guest(&t, &w, OPEN, 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 403", 12) && w.viewer == 9);

    uint32_t state[1] = { 'S' | 0x100U | 0x400U | 0x28U << 16 };      /* Wide, takes touches */
    uint8_t out[16];
    assert(packet(state, out) == 13U && out[4] == 5U && out[7] == 0x28U && out[8] == 1U && out[9] == 0U && out[10] == 1U);
    state[0] = 'S' | 0x200U;
    assert(packet(state, out) == 13U && out[8] == 0U && out[9] == 1U && out[10] == 0U);

    w.viewer = -1; /* Nobody watches: as before */
    guest(&t, &w, "", 0, 0);
    assert(s_sent == 0U);
    puts("app_net module OK");
    return 0;
}
