/* PC test of the dead man's switch rules */
#include "system_manager/destruct_logic.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>

#define T0 1800000000LL
#define DAY 86400LL

int main(void) {
    assert(!rlp_dead_code_ok(NULL) && !rlp_dead_code_ok("") && !rlp_dead_code_ok("12345"));
    assert(rlp_dead_code_ok("123456") && rlp_dead_code_ok("123456789012") && !rlp_dead_code_ok("1234567890123"));
    assert(!rlp_dead_code_ok("111111") && !rlp_dead_code_ok("12345a") && !rlp_dead_code_ok("12 456"));

    /* The clock counts, also while the board was off */
    rlp_dead_t d = { .days = 3, .last_in = T0, .on_min = 5 };
    assert(rlp_dead_left_min(&d, T0 + 60) == 3 * 1440 - 5);
    assert(rlp_dead_left_min(&d, T0 + DAY) == 2 * 1440);
    assert(rlp_dead_left_min(&d, T0 + 3 * DAY - 60) == 1);
    assert(rlp_dead_left_min(&d, T0 + 3 * DAY) == 0 && rlp_dead_left_min(&d, T0 + 900 * DAY) == 0);
    /* No clock, or one that went back: the time switched on counts */
    assert(rlp_dead_left_min(&d, 100) == 3 * 1440 - 5 && rlp_dead_left_min(&d, T0 - DAY) == 3 * 1440 - 5);
    d.on_min = 3 * 1440;
    assert(rlp_dead_left_min(&d, 100) == 0);

    /* Clock set after the check-in: time already gone is kept */
    d = (rlp_dead_t){ .days = 1, .last_in = 0, .on_min = 30 };
    assert(!rlp_dead_set_clock(&d, 1000) && d.last_in == 0);
    assert(rlp_dead_left_min(&d, T0) == 1440 - 30);
    assert(rlp_dead_set_clock(&d, T0) && d.last_in == T0 - 1800);
    assert(!rlp_dead_set_clock(&d, T0 + 50) && rlp_dead_left_min(&d, T0) == 1440 - 30);

    /* Reminder */
    d.days = 0;
    assert(!rlp_dead_warn(&d, 0));
    d.days = 1;
    assert(!rlp_dead_warn(&d, 1440) && rlp_dead_warn(&d, 720));
    d.days = 3;
    assert(!rlp_dead_warn(&d, 1441) && rlp_dead_warn(&d, 1440));
    d.days = 30;
    assert(!rlp_dead_warn(&d, 6 * 1440 + 1) && rlp_dead_warn(&d, 6 * 1440));
    printf("PASS destruct logic\n");
    return 0;
}
