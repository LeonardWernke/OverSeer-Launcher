#include <assert.h>
#include <stdio.h>
#include "pad_logic.h"

int main(void) {
    /* Two rows, given in disorder, with small differences in height */
    rlp_pad_spot_t s[] = { { .x = 200, .y = 101 }, { .x = 50, .y = 20 }, { .x = 50, .y = 105 }, { .x = 300, .y = 24 }, { .x = 120, .y = 98 } };
    rlp_pad_sort(s, 5);
    const rlp_pad_spot_t want[] = { { .x = 50, .y = 20 }, { .x = 300, .y = 24 }, { .x = 50, .y = 105 }, { .x = 120, .y = 98 }, { .x = 200, .y = 101 } };
    for (int i = 0; i < 5; ++i) assert(s[i].x == want[i].x && s[i].y == want[i].y);
    rlp_pad_sort(s, 0);

    assert(rlp_pad_nearest(s, 5, (rlp_pad_spot_t){ .x = 130, .y = 90 }) == 3);
    assert(rlp_pad_move(s, 5, 0, RLP_PAD_RIGHT) == 1 && rlp_pad_move(s, 5, 1, RLP_PAD_LEFT) == 0);
    assert(rlp_pad_move(s, 5, 0, RLP_PAD_DOWN) == 2 && rlp_pad_move(s, 5, 2, RLP_PAD_UP) == 0);
    assert(rlp_pad_move(s, 5, 2, RLP_PAD_RIGHT) == 3);
    assert(rlp_pad_move(s, 5, 0, RLP_PAD_UP) == 0 && rlp_pad_move(s, 5, 0, RLP_PAD_LEFT) == 0);

    rlp_pad_btn_t b = { 0 };
    assert(rlp_pad_button(&b, true, 1000, false) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, true, 1300, false) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, false, 1310, false) == RLP_PAD_NEXT);
    assert(rlp_pad_button(&b, false, 1320, false) == RLP_PAD_NOTHING);
    /* Held: the press comes when it is let go. The clock may run over. */
    assert(rlp_pad_button(&b, true, UINT32_MAX - 100U, false) == RLP_PAD_NOTHING);
    assert(!rlp_pad_armed(&b, 300) && rlp_pad_button(&b, true, 600, false) == RLP_PAD_NOTHING && rlp_pad_armed(&b, 600));
    assert(rlp_pad_button(&b, false, 700, false) == RLP_PAD_PRESS && !rlp_pad_armed(&b, 800));
    assert(rlp_pad_button(&b, false, 5010, false) == RLP_PAD_NOTHING);
    /* Longer: back, once. Very long: calibration, once. Nothing at the release */
    assert(rlp_pad_button(&b, true, 10000, false) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, true, 12500, false) == RLP_PAD_BACK && !rlp_pad_armed(&b, 12600));
    assert(rlp_pad_button(&b, true, 12600, false) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, true, 18000, false) == RLP_PAD_CAL);
    assert(rlp_pad_button(&b, true, 30000, false) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, false, 30001, false) == RLP_PAD_NOTHING);
    /* Held since before: ignored until it is released */
    b.down = b.spent = b.all = true;
    assert(rlp_pad_button(&b, true, 90000, false) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, false, 90001, false) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, true, 90100, true) == RLP_PAD_PRESS);
    assert(rlp_pad_button(&b, true, 99900, true) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, false, 99901, true) == RLP_PAD_NOTHING);

    rlp_pad_steady_t f = { 0 };
    assert(!rlp_pad_steady(&f, true, 1000) && !rlp_pad_steady(&f, false, 1100)); /* Brushed */
    assert(!rlp_pad_steady(&f, true, 1200) && !rlp_pad_steady(&f, true, 1399) && rlp_pad_steady(&f, true, 1400));
    assert(rlp_pad_steady(&f, false, 1500) && rlp_pad_steady(&f, true, 1560)); /* A short gap */
    assert(rlp_pad_steady(&f, false, 2000) && !rlp_pad_steady(&f, false, 2080));
    assert(!rlp_pad_steady(&f, true, 2100) && !rlp_pad_steady(&f, true, 2400) && rlp_pad_steady(&f, true, 2430)); /* Bounced */
    puts("test_pad_logic: OK");
    return 0;
}
