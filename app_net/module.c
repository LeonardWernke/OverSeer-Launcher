/*
 * Runs inside a finished app and sends its screen over the app's own Wi-Fi.
 *
 * The monitor (monitor/) reads the display. This module takes what it writes into a ring and offers the same
 * web calls as scripts/app_screen.py, so the same page shows the picture:
 *   GET /         the page
 *   GET /stream   the picture, with the header X-Key
 *   POST /key?c=  one letter for the monitor, with the header X-Key
 *
 * The installer puts it behind the code of the app and fills in the table below (app_net_logic.c). It starts
 * with the app's network thread, so it runs only if the app uses Wi-Fi.
 *
 * The code lies in flash, where only whole words can be read as data: words(). There are no variables outside
 * the stack of the task, which the app's RTOS takes from the heap.
 */
#include <stddef.h>
#include <stdint.h>

#define PORT       8089U
#define RING       4096U     /* Power of 2 */
#define REQUEST    768U
#define STACK_REST 3072U     /* For this code and the network functions of the app */
#define PRIORITY   3U
#define NO_WAIT    8         /* MSG_DONTWAIT */
#define SET_FLAGS  4         /* F_SETFL */
#define NONBLOCK   0x4000    /* O_NONBLOCK */
#define KEY_LEN    22U
#define KEY_WORDS  6U

/* The order is that of net_fn_t in app_net_logic.h */
typedef struct {
    uint32_t mark[2];
    uint32_t entry;          /* mod_start() */
    void (*network_thread)(void *);
    int  (*task_create)(void (*)(void *), const char *, uint32_t, void *, uint32_t, void *, int);
    void (*delay)(uint32_t);
    int  (*socket)(int, int, int);
    int  (*bind)(int, const void *, uint32_t);
    int  (*listen)(int, int);
    int  (*accept)(int, void *, void *);
    int  (*recvfrom)(int, void *, size_t, int, void *, void *);
    int  (*send)(int, const void *, size_t, int);
    int  (*close)(int);
    int  (*fcntl)(int, int, int);
    volatile struct { uint32_t on, ring, mask, wr, rd, key; } *box; /* mon_net in monitor.c. Core 0 only */
    uint32_t key[KEY_WORDS];
    uint32_t page, page_len;
} table_t;
extern const table_t mod_table;

typedef struct {
    uint8_t ring[RING];
    uint8_t buf[REQUEST];
    int     viewer;          /* Socket of the one who watches, -1: nobody */
    uint32_t stuck;
} work_t;

#define TEXT(name, s) static const char name[] __attribute__((aligned(4), section(".rodata.text"))) = s
#define NO_STORE "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n"
TEXT(k_page, "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Encoding: gzip\r\n" NO_STORE
     "Referrer-Policy: no-referrer\r\nContent-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; "
     "style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'\r\n\r\n");
TEXT(k_stream, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n" NO_STORE "\r\n");
TEXT(k_done, "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n");
TEXT(k_no_key, "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
TEXT(k_unknown, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");

static void words(void *to, const void *from, uint32_t bytes) {
    uint32_t *t = to;
    const volatile uint32_t *f = from;
    for (uint32_t i = 0; i < (bytes + 3U) / 4U; ++i) t[i] = f[i];
}

static void pass_on(const table_t *t, work_t *w);

/* Waits for somebody else. The one who watches gets the picture meanwhile. Returns the ms. */
static uint32_t wait(const table_t *t, work_t *w) {
    uint32_t ms = 10;
    if (w->viewer >= 0) {
        pass_on(t, w);
        ms = 4;
    }
    t->delay(ms);
    return ms;
}

/* Gives up after 3 s without progress, or 15 s of waiting in all */
static int send_all(const table_t *t, work_t *w, int s, const uint8_t *p, uint32_t n) {
    uint32_t all = 0;
    for (uint32_t bad = 0; n > 0U && bad < 3000U && all < 15000U;) {
        const int k = t->send(s, p, n, NO_WAIT);
        if (k > 0) {
            p += k;
            n -= (uint32_t)k;
            bad = 0;
        } else {
            const uint32_t ms = wait(t, w);
            bad += ms;
            all += ms;
        }
    }
    return n == 0U;
}

static int send_flash(const table_t *t, work_t *w, int s, const void *from, uint32_t n) {
    const uint8_t *f = from;
    while (n > 0U) {
        const uint32_t k = n < 512U ? n : 512U;
        words(w->buf, f, k);
        if (!send_all(t, w, s, w->buf, k)) return 0;
        f += k;
        n -= k;
    }
    return 1;
}
#define SEND(text) send_flash(t, w, s, text, sizeof(text) - 1U)

/* Compares with numbers in the code: texts in flash cannot be read letter by letter */
#define FOUR(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
static uint32_t four(const uint8_t *p) { return FOUR(p[0], p[1], p[2], p[3]); }
static int begins(const uint8_t *p, uint32_t a, uint32_t b) { return four(p) == a && four(p + 4) == b; }

/* The header "X-Key: " with the right key, in a time that says nothing about the key */
static int allowed(const table_t *t, const uint8_t *b, uint32_t n) {
    uint8_t key[KEY_WORDS * 4U];
    words(key, t->key, sizeof(key));
    for (uint32_t i = 0; i + 9U + KEY_LEN <= n; ++i) {
        const uint8_t *const h = b + i + 1U;
        if (b[i] != '\n' || (four(h) | 0x20200020U) != FOUR('x', '-', 'k', 'e') || (h[4] | 0x20U) != 'y' ||
            h[5] != ':' || h[6] != ' ') continue;
        uint32_t diff = 0;
        for (uint32_t k = 0; k < KEY_LEN; ++k) diff |= (uint32_t)h[7U + k] ^ key[k];
        return diff == 0U && i + 8U + KEY_LEN < n && h[7U + KEY_LEN] == '\r';
    }
    return 0;
}

static void end_viewer(const table_t *t, work_t *w) {
    t->box->on = 0;
    if (w->viewer >= 0) t->close(w->viewer);
    w->viewer = -1;
}

static void answer(const table_t *t, work_t *w, int s) {
    uint8_t *const b = w->buf;
    uint32_t n = 0;
    int whole = 0;
    for (uint32_t waited = 0; waited < 1000U && !whole && n < REQUEST;) {
        const int k = t->recvfrom(s, b + n, REQUEST - n, NO_WAIT, 0, 0);
        if (k == 0) break;
        if (k < 0) {
            waited += wait(t, w);
            continue;
        }
        n += (uint32_t)k;
        whole = n > 4U && b[n - 1U] == '\n' && b[n - 3U] == '\n';
    }
    if (n < 20U) { /* Browsers open connections that they may never use */
        t->close(s);
        return;
    }
    if (begins(b, FOUR('G', 'E', 'T', ' '), FOUR('/', ' ', 'H', 'T'))) {
        if (SEND(k_page)) send_flash(t, w, s, (const void *)t->page, t->page_len);
    } else if (begins(b, FOUR('G', 'E', 'T', ' '), FOUR('/', 's', 't', 'r'))) {
        if (!allowed(t, b, n)) {
            SEND(k_no_key);
        } else {
            end_viewer(t, w);      /* The newest one watches */
            t->delay(50);          /* The monitor sees that and stops writing */
            if (SEND(k_stream)) {
                t->box->ring = (uint32_t)w->ring;
                t->box->mask = RING - 1U;
                t->box->wr = t->box->rd = t->box->key = 0;
                w->viewer = s;
                w->stuck = 0;
                t->box->on = 1;
                return;
            }
        }
    } else if (begins(b, FOUR('P', 'O', 'S', 'T'), FOUR(' ', '/', 'k', 'e')) && four(b + 8) == FOUR('y', '?', 'c', '=')) {
        const uint32_t c = b[12];
        if (!allowed(t, b, n)) {
            SEND(k_no_key);
        } else {
            SEND(k_done);
            if (c == 'x') t->delay(100); /* The answer goes out first: this ends the app */
            if (c == 'a' || c == 'w' || c == 'u' || c == 'f' || c == 'x') t->box->key = c;
        }
    } else {
        SEND(k_unknown);
    }
    t->close(s);
}

static void pass_on(const table_t *t, work_t *w) {
    uint8_t x;
    if (t->recvfrom(w->viewer, &x, 1, NO_WAIT, 0, 0) == 0) { /* Gone */
        end_viewer(t, w);
        return;
    }
    for (uint32_t i = 0; i < 4U; ++i) {
        const uint32_t rd = t->box->rd, have = t->box->wr - rd, at = rd & (RING - 1U);
        if (have == 0U) return;
        const uint32_t n = have < RING - at ? have : RING - at;
        const int k = t->send(w->viewer, w->ring + at, n, NO_WAIT);
        if (k <= 0) {
            if (++w->stuck > 1000U) end_viewer(t, w);
            return;
        }
        w->stuck = 0;
        t->box->rd = rd + (uint32_t)k;
        if ((uint32_t)k < n) return;
    }
}

static void run(void *arg) {
    (void)arg;
    const table_t *const t = &mod_table;
    work_t w;
    int door = -1;
    w.viewer = -1;
    t->delay(3000); /* The app starts first */
    for (;;) {
        if (door < 0) {
            /* sockaddr_in: length, family, port, any address */
            const uint32_t addr[4] = { 16U | 2U << 8 | (PORT >> 8) << 16 | (PORT & 0xFFU) << 24, 0, 0, 0 };
            door = t->socket(2, 1, 0);
            if (door >= 0 && (t->bind(door, addr, 16) < 0 || t->listen(door, 2) < 0 || t->fcntl(door, SET_FLAGS, NONBLOCK) < 0)) {
                t->close(door);
                door = -1;
            }
            if (door < 0) {
                t->delay(2000);
                continue;
            }
        }
        const int s = t->accept(door, 0, 0);
        if (s >= 0) answer(t, &w, s);
        if (w.viewer >= 0) {
            pass_on(t, &w);
            t->delay(4);
        } else {
            t->delay(50);
        }
    }
}

/* Takes the place of the app's network thread, starts the task, and then is that thread. If there is no
 * memory for the task, the app runs without it. */
void mod_start(void *arg) {
    const table_t *const t = &mod_table;
    const uint32_t name[1] = { FOUR('s', 'e', 'e', 'r') };
    uint32_t name0[2] = { name[0], 0 };
    t->task_create(run, (const char *)name0, RING + REQUEST + STACK_REST, 0, PRIORITY, 0, 0);
    t->network_thread(arg);
}
