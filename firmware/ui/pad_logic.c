#include "pad_logic.h"

#define ROW 14 /* Middles that are this close in height are in one row */

static void swap(rlp_pad_spot_t *a, rlp_pad_spot_t *b) {
    const rlp_pad_spot_t t = *a;
    *a = *b;
    *b = t;
}

static void sort_part(rlp_pad_spot_t *s, size_t n, bool by_x) {
    for (size_t i = 1; i < n; ++i) {
        for (size_t j = i; j > 0U; --j) {
            if (by_x ? s[j].x >= s[j - 1U].x : s[j].y >= s[j - 1U].y) break;
            swap(&s[j], &s[j - 1U]);
        }
    }
}

void rlp_pad_sort(rlp_pad_spot_t *s, size_t n) {
    sort_part(s, n, false);
    for (size_t from = 0; from < n;) {
        size_t to = from + 1U;
        while (to < n && s[to].y - s[from].y < ROW) to++;
        sort_part(s + from, to - from, true);
        from = to;
    }
}

static int gap(int a, int b) { return a > b ? a - b : b - a; }

size_t rlp_pad_nearest(const rlp_pad_spot_t *s, size_t n, rlp_pad_spot_t at) {
    size_t best = 0;
    int    best_d = INT32_MAX;
    for (size_t i = 0; i < n; ++i) {
        const int d = gap(s[i].x, at.x) + gap(s[i].y, at.y);
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

size_t rlp_pad_move(const rlp_pad_spot_t *s, size_t n, size_t cur, rlp_pad_dir_t dir) {
    size_t best = cur;
    int    best_d = INT32_MAX;
    for (size_t i = 0; i < n; ++i) {
        const int dx = s[i].x - s[cur].x, dy = s[i].y - s[cur].y;
        const bool flat = dir == RLP_PAD_LEFT || dir == RLP_PAD_RIGHT;
        const int ahead = dir == RLP_PAD_LEFT ? -dx : dir == RLP_PAD_RIGHT ? dx : dir == RLP_PAD_UP ? -dy : dy;
        if (ahead < (flat ? 4 : ROW)) continue;
        /* Things straight ahead win over closer ones at the side */
        const int d = ahead + 3 * gap(flat ? dy : dx, 0);
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

rlp_pad_act_t rlp_pad_button(rlp_pad_btn_t *b, bool down, uint32_t now, bool at_once) {
    if (down && !b->down) {
        b->down = true;
        b->since = now;
        b->spent = b->all = at_once;
        return at_once ? RLP_PAD_PRESS : RLP_PAD_NOTHING;
    }
    const uint32_t held = now - b->since;
    if (down) {
        if (!b->spent && held >= RLP_PAD_BACK_MS) {
            b->spent = true;
            return RLP_PAD_BACK;
        }
        if (b->spent && !b->all && held >= RLP_PAD_CAL_MS) {
            b->all = true;
            return RLP_PAD_CAL;
        }
        return RLP_PAD_NOTHING;
    }
    const bool counts = b->down && !b->spent;
    b->down = false;
    return !counts ? RLP_PAD_NOTHING : held >= RLP_PAD_HOLD_MS ? RLP_PAD_PRESS : RLP_PAD_NEXT;
}

bool rlp_pad_armed(const rlp_pad_btn_t *b, uint32_t now) {
    return b->down && !b->spent && (uint32_t)(now - b->since) >= RLP_PAD_HOLD_MS;
}

bool rlp_pad_steady(rlp_pad_steady_t *s, bool down, uint32_t now) {
    if (down != s->raw) {
        s->raw = down;
        s->at = now;
    }
    const uint32_t same = now - s->at;
    if (!s->out && down && same >= 200U && (uint32_t)(now - s->off) >= 350U) s->out = true;
    if (s->out && !down && same >= 80U) {
        s->out = false;
        s->off = now;
    }
    return s->out;
}
