#include <assert.h>
#include <stdio.h>
#include "pad_logic.h"

int main(void) {
    /* Two rows, given in disorder, with small differences in height */
    rlp_pad_spot_t s[] = { { 200, 101 }, { 50, 20 }, { 50, 105 }, { 300, 24 }, { 120, 98 } };
    rlp_pad_sort(s, 5);
    const rlp_pad_spot_t want[] = { { 50, 20 }, { 300, 24 }, { 50, 105 }, { 120, 98 }, { 200, 101 } };
    for (int i = 0; i < 5; ++i) assert(s[i].x == want[i].x && s[i].y == want[i].y);
    rlp_pad_sort(s, 0);

    assert(rlp_pad_nearest(s, 5, (rlp_pad_spot_t){ 130, 90 }) == 3);
    assert(rlp_pad_move(s, 5, 0, RLP_PAD_RIGHT) == 1 && rlp_pad_move(s, 5, 1, RLP_PAD_LEFT) == 0);
    assert(rlp_pad_move(s, 5, 0, RLP_PAD_DOWN) == 2 && rlp_pad_move(s, 5, 2, RLP_PAD_UP) == 0);
    assert(rlp_pad_move(s, 5, 2, RLP_PAD_RIGHT) == 3);
    assert(rlp_pad_move(s, 5, 0, RLP_PAD_UP) == 0 && rlp_pad_move(s, 5, 0, RLP_PAD_LEFT) == 0);

    rlp_pad_btn_t b = { 0 };
    assert(rlp_pad_button(&b, true, 1000, false) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, true, 1300, false) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, false, 1310, false) == RLP_PAD_NEXT);
    assert(rlp_pad_button(&b, false, 1320, false) == RLP_PAD_NOTHING);
    /* Held: one press, and nothing at the release. The clock may run over. */
    assert(rlp_pad_button(&b, true, UINT32_MAX - 100U, false) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, true, 600, false) == RLP_PAD_PRESS);
    assert(rlp_pad_button(&b, true, 5000, false) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, false, 5010, false) == RLP_PAD_NOTHING);
    /* Held since before: ignored until it is released */
    b.down = b.spent = true;
    assert(rlp_pad_button(&b, true, 9000, false) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, false, 9001, false) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, true, 9100, true) == RLP_PAD_PRESS);
    assert(rlp_pad_button(&b, true, 9900, true) == RLP_PAD_NOTHING);
    assert(rlp_pad_button(&b, false, 9901, true) == RLP_PAD_NOTHING);
    puts("test_pad_logic: OK");
    return 0;
}
