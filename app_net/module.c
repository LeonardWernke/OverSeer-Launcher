/*
 * Runs inside a finished app and sends its screen over the app's own Wi-Fi.
 *
 * The monitor (monitor/) reads the display. This module takes what it writes into a ring and offers the same
 * web calls as scripts/app_screen.py, so the same page shows the picture:
 *   GET /         the page
 *   GET /hello    16 random bytes for the next session
 *   GET /stream   the picture, with the header X-Key
 *   POST /key     one letter for the monitor, or 't' and three bytes, with the header X-Key
 *
 * Everything but the page itself is encrypted (crypt.h). The key of the address never crosses the network:
 *   Session key   HChaCha20(key of the address, the 16 bytes). A stream uses them up.
 *   X-Key         42 or 48 hex digits: a number, one or four encrypted bytes and their tag. Nonce: 1, the number, 0.
 *                 For the stream the letter is 's', for the monitor one of its letters. Each number
 *                 must be higher than the one before, so a request that somebody recorded does nothing.
 *   Picture       pieces: 2 bytes length, the encrypted bytes, their tag. Nonce: 2, number of the piece, 0.
 *
 * The installer puts it behind the code of the app and fills in the table below (app_net_logic.c). It starts
 * with the app's network thread, so it runs only if the app uses Wi-Fi.
 *
 * The code lies in flash, where only whole words can be read as data: words(). There are no variables outside
 * the stack of the task, which the app's RTOS takes from the heap.
 */
#include <stddef.h>
#include <stdint.h>
#include "crypt.h"

#define PORT       8089U
#define PLACE      241U      /* Words: one, and up to 320 pixels with 3 bytes */
#ifndef RING_AT
#define RING_AT(t) ((const volatile uint32_t *)(t)->box->ring)
#endif
#define REQUEST    768U
#define PIECE      1024U     /* Bytes of the picture that are encrypted together */
#define PACKET     (8U + 1U + 320U * 2U + 8U) /* The longest one */
#define STACK_REST 3584U     /* For this code and the network functions of the app */
#define PRIORITY   3U
#define NO_WAIT    8         /* MSG_DONTWAIT */
#define SET_FLAGS  4         /* F_SETFL */
#define NONBLOCK   0x4000    /* O_NONBLOCK */
#define KEY_WORDS  6U        /* 22 letters and zeros */
#define PROOF      21U       /* Number, letter, tag */
#define PROOF_LONG 24U       /* The same with a position: 't' and three bytes, see monitor.c */

/* Random numbers of the chip. They are good while the radio is on, and it is when somebody asks. */
#ifndef RANDOM
#define RANDOM() (*(volatile uint32_t *)0x3FF75144U)
#endif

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
    volatile struct { uint32_t on, ring, places, wr, rd, key; } *box; /* mon_net in monitor.c. Core 0 only */
    uint32_t key[KEY_WORDS];
    uint32_t page, page_len;
} table_t;
extern const table_t mod_table;

typedef struct {
    uint32_t row[PLACE];
    uint8_t buf[REQUEST];
    int     viewer;          /* Socket of the one who watches, -1: nobody */
    uint32_t stuck;
    uint32_t salt[4];        /* For the next session */
    uint32_t has_salt;
    uint32_t key[8];         /* Of the session of the viewer */
    uint32_t pieces;         /* Sent in this session */
    uint32_t last;           /* Number of the last request */
    uint8_t  piece[2U + PIECE + TAG];
    uint32_t piece_len, piece_at;
} work_t;

#define TEXT(name, s) static const char name[] __attribute__((aligned(4), section(".rodata.text"))) = s
#define NO_STORE "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n"
TEXT(k_page, "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Encoding: gzip\r\n" NO_STORE
     "Referrer-Policy: no-referrer\r\nContent-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; "
     "style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'\r\n\r\n");
TEXT(k_stream, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n" NO_STORE "\r\n");
TEXT(k_hello, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: 16\r\n" NO_STORE "\r\n");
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
        ms = 2;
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

static uint32_t digit(uint32_t c) {
    if (c - '0' < 10U) return c - '0';
    c = (c | 0x20U) - 'a';
    return c < 6U ? c + 10U : 16U;
}

/* The proof in the header "X-Key: ". Returns its length, 0: there is none */
static uint32_t find_proof(const uint8_t *b, uint32_t n, uint8_t proof[PROOF_LONG]) {
    for (uint32_t i = 0; i + 9U + 2U * PROOF < n; ++i) {
        const uint8_t *const h = b + i + 1U;
        if (b[i] != '\n' || (four(h) | 0x20200020U) != FOUR('x', '-', 'k', 'e') || (h[4] | 0x20U) != 'y' ||
            h[5] != ':' || h[6] != ' ') continue;
        uint32_t k = 0;
        for (; k < PROOF_LONG && i + 10U + 2U * k < n; ++k) {
            const uint32_t x = digit(h[7U + 2U * k]), y = digit(h[8U + 2U * k]);
            if (x > 15U || y > 15U) break;
            proof[k] = (uint8_t)(x << 4 | y);
        }
        return h[7U + 2U * k] == '\r' && (k == PROOF || k == PROOF_LONG) ? k : 0U;
    }
    return 0;
}

/* The letter in a proof of `len` bytes, and above it the other three. 0: it was not made with this key. In a time
 * that says nothing about the tag */
static uint32_t open_proof(const uint32_t key[8], uint8_t proof[PROOF_LONG], uint32_t len) {
    const uint32_t nonce[3] = { 1, c_rd(proof), 0 }, n = len - 4U - TAG;
    uint8_t tag[TAG];
    uint32_t diff = 0;
    c_tag(key, nonce, proof + 4, n, tag);
    for (uint32_t i = 0; i < TAG; ++i) diff |= (uint32_t)tag[i] ^ proof[4U + n + i];
    if (diff != 0U) return 0;
    c_xor(key, nonce, proof + 4, n);
    return n == 1U ? proof[4] : c_rd(proof + 4);
}

static void next_salt(const table_t *t, work_t *w) {
    if (w->has_salt) return;
    for (uint32_t i = 0; i < 4U; ++i) {
        t->delay(1); /* The chip needs a moment to collect noise */
        w->salt[i] = RANDOM();
    }
    w->has_salt = 1;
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
    uint8_t proof[PROOF_LONG];
    uint32_t len;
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
    } else if (begins(b, FOUR('G', 'E', 'T', ' '), FOUR('/', 'h', 'e', 'l'))) {
        next_salt(t, w);
        if (SEND(k_hello)) {
            for (uint32_t i = 0; i < 4U; ++i) c_wr(b + 4U * i, w->salt[i]);
            send_all(t, w, s, b, 16);
        }
    } else if (begins(b, FOUR('G', 'E', 'T', ' '), FOUR('/', 's', 't', 'r'))) {
        uint32_t key[8];
        words(key, t->key, KEY_WORDS * 4U);
        key[6] = key[7] = 0;
        c_session(key, key, w->salt);
        if (!w->has_salt || !(len = find_proof(b, n, proof)) || open_proof(key, proof, len) != 's') {
            SEND(k_no_key);
        } else {
            w->has_salt = 0;       /* Never the same session key again */
            end_viewer(t, w);      /* The newest one watches */
            t->delay(50);          /* The monitor sees that and stops writing */
            if (SEND(k_stream)) {
                for (uint32_t i = 0; i < 8U; ++i) w->key[i] = key[i];
                w->pieces = w->piece_len = w->piece_at = 0;
                w->last = c_rd(proof);
                t->box->wr = t->box->rd = t->box->key = 0;
                w->viewer = s;
                w->stuck = 0;
                t->box->on = 1;
                return;
            }
        }
    } else if (begins(b, FOUR('P', 'O', 'S', 'T'), FOUR(' ', '/', 'k', 'e'))) {
        const uint32_t c = w->viewer >= 0 && (len = find_proof(b, n, proof)) && c_rd(proof) > w->last ? open_proof(w->key, proof, len) : 0U;
        if (c == 0U) {
            SEND(k_no_key);
        } else {
            w->last = c_rd(proof);
            SEND(k_done);
            if (c == 'x') t->delay(100); /* The answer goes out first: this ends the app */
            if (c == 'a' || c == 'w' || c == 'u' || c == 'f' || c == 'x' ||
                (c & 0x808080FFU) == (0x80808000U | 't')) t->box->key = c;
        }
    } else {
        SEND(k_unknown);
    }
    t->close(s);
}

/* Same packing as firmware/core/web_ui/live_logic.c */
static uint32_t pack(const uint16_t *px, uint32_t n, uint8_t *o) {
    uint8_t *const start = o;
    uint32_t i = 0;
    while (i < n) {
        uint32_t r = 1;
        while (r < 128U && i + r < n && px[i + r] == px[i]) r++;
        if (r >= 3U || i + r == n) {
            *o++ = (uint8_t)(r - 1U);
            *o++ = (uint8_t)(px[i] >> 8);
            *o++ = (uint8_t)px[i];
            i += r;
            continue;
        }
        uint8_t *const head = o++;
        uint32_t len = 0;
        while (len < 128U && i < n && !(i + 2U < n && px[i] == px[i + 1U] && px[i] == px[i + 2U])) {
            *o++ = (uint8_t)(px[i] >> 8);
            *o++ = (uint8_t)px[i];
            i++;
            len++;
        }
        *head = (uint8_t)(127U + len);
    }
    return (uint32_t)(o - start);
}

/* What the monitor left in one place becomes a packet as in monitor.c. Returns its length. */
static uint32_t packet(uint32_t *from, uint8_t *o) {
    const uint32_t head = from[0], wide = head >> 8 & 1U, row = head >> 16;
    uint32_t n;
    if ((head & 0xFFU) == 'S') {
        o[6] = 1;                          /* Version */
        o[7] = (uint8_t)row;               /* MADCTL */
        o[8] = (uint8_t)wide;
        o[9] = (uint8_t)(head >> 9 & 1U);
        o[10] = (uint8_t)(head >> 10 & 1U);
        n = 5;
        o[3] = 0;
    } else {
        /* 3 bytes a pixel become 2, in the same place */
        const uint32_t count = wide ? 320U : 240U;
        uint16_t *const px = (uint16_t *)(from + 1);
        const uint8_t *f = (const uint8_t *)(from + 1);
        for (uint32_t i = 0; i < count; ++i, f += 3) {
            const uint32_t c = (f[0] & 0xF8U) << 8 | (f[1] & 0xFCU) << 3 | f[2] >> 3;
            px[i] = (uint16_t)c;
        }
        o[6] = (uint8_t)(wide | (row >> 8) << 1);
        n = 1U + pack(px, count, o + 7);
        o[3] = (uint8_t)row;
    }
    o[0] = 0xA5;
    o[1] = 0x5A;
    o[2] = (uint8_t)head;
    o[4] = (uint8_t)n;
    o[5] = (uint8_t)(n >> 8);
    uint32_t a = 0, b = 0;
    for (uint32_t i = 2; i < 6U + n; ++i) { /* Fletcher-16 */
        a += o[i];
        if (a >= 255U) a -= 255U;
        b += a;
        if (b >= 255U) b -= 255U;
    }
    o[6U + n] = (uint8_t)a;
    o[7U + n] = (uint8_t)b;
    return 8U + n;
}

static void pass_on(const table_t *t, work_t *w) {
    uint8_t x;
    if (t->recvfrom(w->viewer, &x, 1, NO_WAIT, 0, 0) == 0) { /* Gone */
        end_viewer(t, w);
        return;
    }
    for (uint32_t i = 0; i < 8U; ++i) {
        if (w->piece_at == w->piece_len) {
            uint32_t n = 0;
            while (t->box->rd != t->box->wr && n + PACKET <= PIECE) {
                /* The rows wait in the slow memory of the monitor */
                const volatile uint32_t *const from = RING_AT(t) + t->box->rd % t->box->places * PLACE;
                const uint32_t head = w->row[0] = from[0];
                const uint32_t words = (head & 0xFFU) != 'R' ? 1U : head & 0x100U ? PLACE : 1U + 240U * 3U / 4U;
                for (uint32_t i = 1; i < words; ++i) w->row[i] = from[i];
                n += packet(w->row, w->piece + 2U + n);
                t->box->rd++;
            }
            if (n == 0U) return;
            const uint32_t nonce[3] = { 2, w->pieces, 0 };
            if (++w->pieces == 0U) { /* No number twice */
                end_viewer(t, w);
                return;
            }
            w->piece[0] = (uint8_t)n;
            w->piece[1] = (uint8_t)(n >> 8);
            c_xor(w->key, nonce, w->piece + 2, n);
            c_tag(w->key, nonce, w->piece + 2, n, w->piece + 2 + n);
            w->piece_len = 2U + n + TAG;
            w->piece_at = 0;
        }
        const uint32_t left = w->piece_len - w->piece_at;
        const int k = t->send(w->viewer, w->piece + w->piece_at, left, NO_WAIT);
        if (k <= 0) {
            if (++w->stuck > 1000U) end_viewer(t, w);
            return;
        }
        w->stuck = 0;
        w->piece_at += (uint32_t)k;
        if ((uint32_t)k < left) return;
    }
}

static void run(void *arg) {
    (void)arg;
    const table_t *const t = &mod_table;
    work_t w;
    int door = -1;
    w.viewer = -1;
    w.has_salt = 0;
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
            t->delay(2);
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
    t->task_create(run, (const char *)name0, sizeof(work_t) + STACK_REST, 0, PRIORITY, 0, 0);
    t->network_thread(arg);
}
