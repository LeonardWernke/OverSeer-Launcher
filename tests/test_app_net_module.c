/* The module that runs inside apps (app_net/module.c): requests of others must not stop the picture. */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "../app_net/module.c"

#define VIEWER 7
static uint32_t s_ms, s_sent, s_gap, s_last;
static uint32_t s_box[6];
#define BOX ((volatile uint32_t *)s_box)
static uint8_t  s_answer[60000];
static uint32_t s_answer_n;
static const char *s_ask;
static uint32_t s_ask_at, s_ask_step; /* 0: silent */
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
    if (s == VIEWER || !s_ask_step || !s_ask[s_ask_at]) return -1;
    size_t k = strlen(s_ask + s_ask_at);
    if (k > s_ask_step) k = s_ask_step;
    if (k > n) k = n;
    memcpy(b, s_ask + s_ask_at, k);
    s_ask_at += (uint32_t)k;
    return (int)k;
}
static int t_send(int s, const void *b, size_t n, int f) {
    (void)f;
    if (s == VIEWER) {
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
static int t_close(int s) { if (s != VIEWER) s_closed = true; return 0; }

const table_t mod_table; /* Only the start of the module needs it */

static void guest(table_t *t, work_t *w, const char *ask, uint32_t step, int slow) {
    s_ask = ask;
    s_ask_at = s_answer_n = s_sent = s_gap = s_calls = 0;
    s_ask_step = step;
    s_slow = slow;
    s_closed = false;
    s_last = s_ms;
    const uint32_t from = s_ms;
    answer(t, w, 9);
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
    guest(&t, &w, "GET /stream HTTP/1.1\r\nX-Key: ABCDEFGHIJKLMNOPQRSTUX\r\n\r\n", 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 403", 12) && w.viewer == VIEWER && BOX[0] == 1U);
    guest(&t, &w, "POST /key?c=x HTTP/1.1\r\nHost: x\r\n\r\n", 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 403", 12) && BOX[5] == 0U);
    guest(&t, &w, "POST /key?c=w HTTP/1.1\r\nX-Key: ABCDEFGHIJKLMNOPQRSTUV\r\n\r\n", 500, 0);
    assert(!memcmp(s_answer, "HTTP/1.1 204", 12) && BOX[5] == 'w');

    w.viewer = -1; /* Nobody watches: as before */
    guest(&t, &w, "", 0, 0);
    assert(s_sent == 0U);
    puts("app_net module OK");
    return 0;
}
