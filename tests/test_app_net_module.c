/* The module that runs inside apps (app_net/module.c): requests of others must not stop the picture. */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
static unsigned s_random;
#define RANDOM() (0x03020100U + 0x04040404U * s_random++) /* 0, 1, 2... */
static unsigned char s_ring[2048]; /* In the monitor's memory */
#define RING_AT(t) s_ring
#include "../app_net/module.c"

#define VIEWER 7
static uint32_t s_ms, s_sent, s_gap, s_last;
static uint32_t s_box[6];
#define BOX ((volatile uint32_t *)s_box)
static uint8_t  s_answer[60000];
static uint32_t s_answer_n;
static const char *s_ask;
static uint32_t s_ask_at, s_ask_step; /* 0: silent */
static uint8_t  s_seen[600000];        /* What the viewer gets */
static int      s_viewer = VIEWER, s_part; /* s_part: the viewer takes only so many bytes at once */
static int      s_slow;               /* The guest takes one byte in so many calls, 0: all at once, -1: never */
static uint32_t s_calls;
static bool     s_closed;

static void t_delay(uint32_t ms) {
    s_ms += ms;
    BOX[3] += ms * 20U; /* The monitor writes 20 bytes a ms */
    if (BOX[3] - BOX[4] > RING) BOX[3] = BOX[4] + RING;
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
    static work_t w;
    t.box = (void *)s_box;
    memcpy(t.key, "ABCDEFGHIJKLMNOPQRSTUV\0", 24);
    w.viewer = VIEWER;
    BOX[0] = 1;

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
#define END  "POST /key HTTP/1.1\r\nX-Key: 0200000099e773b00ebdebcff9c8605884077a1991\r\n\r\n"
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
    for (uint32_t i = 0; i < RING; ++i) s_ring[i] = (uint8_t)(i * 7U ^ i >> 5);
    s_sent = 0;
    s_part = 97;
    for (int i = 0; i < 2000; ++i) wait(&t, &w);
    uint32_t at = 0, got = 0, number = 0;
    while (at + 2U <= s_sent) {
        const uint32_t n = s_seen[at] | (uint32_t)s_seen[at + 1U] << 8, nonce[3] = { 2, number++, 0 };
        uint8_t tag[TAG];
        assert(n > 0U && n <= PIECE);
        if (at + 2U + n + TAG > s_sent) break;
        c_tag(w.key, nonce, s_seen + at + 2, n, tag);
        assert(!memcmp(tag, s_seen + at + 2U + n, TAG));
        c_xor(w.key, nonce, s_seen + at + 2, n);
        for (uint32_t i = 0; i < n; ++i, ++got) assert(s_seen[at + 2U + i] == s_ring[got % RING]);
        at += 2U + n + TAG;
    }
    printf("  %u B of picture in %u pieces\n", got, number);
    assert(got > 100000U);
    s_part = 0;

    guest(&t, &w, OPEN, 500, 0);                                     /* Recorded and sent again: nothing */
    assert(!memcmp(s_answer, "HTTP/1.1 403", 12) && w.viewer == 9);
    guest(&t, &w, WIDE, 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 204", 12) && BOX[5] == 'w');
    BOX[5] = 0;
    guest(&t, &w, WIDE, 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 403", 12) && BOX[5] == 0U);
    guest(&t, &w, END, 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 204", 12) && BOX[5] == 'x');
    BOX[5] = 0;
    guest(&t, &w, "GET /hello HTTP/1.1\r\nHost: x\r\n\r\n", 500, 0);  /* A new session has other bytes */
    assert(s_answer[s_answer_n - 16U] == 16U);
    guest(&t, &w, OPEN, 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 403", 12) && w.viewer == 9);

    w.viewer = -1; /* Nobody watches: as before */
    guest(&t, &w, "", 0, 0);
    assert(s_sent == 0U);
    puts("app_net module OK");
    return 0;
}
