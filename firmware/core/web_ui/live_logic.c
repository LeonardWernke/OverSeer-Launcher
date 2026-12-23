#include "web_ui/live_logic.h"

#include <string.h>

static bool same(const uint8_t *px, size_t a, size_t b) {
    return px[a * 2U] == px[b * 2U] && px[a * 2U + 1U] == px[b * 2U + 1U];
}

static size_t run_at(const uint8_t *px, size_t i, size_t n) {
    size_t r = 1;
    while (r < 128U && i + r < n && same(px, i, i + r)) r++;
    return r;
}

size_t rlp_live_pack(const uint8_t *px, size_t n, uint8_t *out, size_t cap) {
    size_t i = 0, o = 0;
    while (i < n) {
        const size_t r = run_at(px, i, n);
        if (r >= 3U || i + r == n) {
            if (o + 3U > cap) return 0;
            out[o++] = (uint8_t)(r - 1U);
            out[o++] = px[i * 2U];
            out[o++] = px[i * 2U + 1U];
            i += r;
            continue;
        }
        size_t len = r;
        while (len < 128U && i + len < n && run_at(px, i + len, n) < 3U) len++;
        if (o + 1U + len * 2U > cap) return 0;
        out[o++] = (uint8_t)(127U + len);
        memcpy(out + o, px + i * 2U, len * 2U);
        o += len * 2U;
        i += len;
    }
    return o;
}

uint64_t rlp_live_all(unsigned height) {
    const unsigned n = (height + RLP_LIVE_LINES - 1U) / RLP_LIVE_LINES;
    return n >= 64U ? UINT64_MAX : ((uint64_t)1 << n) - 1U;
}

uint64_t rlp_live_bands(int y1, int y2) {
    if (y2 < 0 || y2 < y1) return 0;
    const unsigned first = y1 > 0 ? (unsigned)y1 / RLP_LIVE_LINES : 0U;
    return rlp_live_all((unsigned)y2 + 1U) & ~rlp_live_all(first * RLP_LIVE_LINES);
}

bool rlp_live_key_ok(int key) { return (key >= 32 && key <= 126) || key == 8 || key == 13 || key == 27; }

static rlp_live_ev_t *at(rlp_live_input_t *q, unsigned i) { return &q->ev[(q->first + i) % RLP_LIVE_QUEUE]; }

static void drop_first(rlp_live_input_t *q) {
    q->first = (uint8_t)((q->first + 1U) % RLP_LIVE_QUEUE);
    q->count--;
}

void rlp_live_push(rlp_live_input_t *q, const rlp_live_ev_t *ev) {
    if (q->count >= RLP_LIVE_QUEUE) {
        if (ev->type != RLP_LIVE_EV_UP) return;
        q->count--;
    }
    *at(q, q->count) = *ev;
    q->count++;
}

void rlp_live_step(rlp_live_input_t *q, uint32_t now_ms) {
    if (q->count == 0U) {
        if (q->down && now_ms - q->last_ms > RLP_LIVE_HOLD_MS) q->down = false;
        return;
    }
    rlp_live_ev_t *e = at(q, 0);
    if (e->type == RLP_LIVE_EV_KEY) {
        q->down = false;
        return;
    }
    /* Of several movements only the last one counts, but a touch starts where it started. */
    while (q->down && e->type == RLP_LIVE_EV_DOWN && q->count > 1U && at(q, 1)->type == RLP_LIVE_EV_DOWN) {
        drop_first(q);
        e = at(q, 0);
    }
    q->down = e->type == RLP_LIVE_EV_DOWN;
    q->x = e->x;
    q->y = e->y;
    q->last_ms = now_ms;
    drop_first(q);
}

uint8_t rlp_live_next_key(rlp_live_input_t *q) {
    if (q->count == 0U || q->down || at(q, 0)->type != RLP_LIVE_EV_KEY) return 0;
    const uint8_t k = at(q, 0)->key;
    drop_first(q);
    return k;
}
