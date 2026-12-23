#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "system_manager/clock_logic.h"

int main(void) {
    char b[40];
    struct tm t = { .tm_year = 126, .tm_mon = 11, .tm_mday = 22, .tm_wday = 2, .tm_hour = 14, .tm_min = 5 };
    rlp_clock_fmt_time(b, sizeof(b), &t, false); assert(!strcmp(b, "14:05"));
    rlp_clock_fmt_time(b, sizeof(b), &t, true);  assert(!strcmp(b, "2:05"));
    rlp_clock_fmt_date(b, sizeof(b), &t, false); assert(!strcmp(b, "Tue 22 Dec 2026"));
    rlp_clock_fmt_date(b, sizeof(b), &t, true);  assert(!strcmp(b, "Tue 22 Dec 2026 PM"));
    t.tm_hour = 0;
    rlp_clock_fmt_time(b, sizeof(b), &t, true);  assert(!strcmp(b, "12:05"));
    rlp_clock_fmt_date(b, sizeof(b), &t, true);  assert(!strcmp(b, "Tue 22 Dec 2026 AM"));
    t.tm_hour = 12;
    rlp_clock_fmt_time(b, sizeof(b), &t, true);  assert(!strcmp(b, "12:05"));

    for (int h12 = 0; h12 < 2; ++h12) {
        for (int m = -1; m < 1440; ++m) {
            char art[RLP_CLOCK_ART_SIZE + 1];
            art[RLP_CLOCK_ART_SIZE] = 0x7F; /* Guard */
            t.tm_hour = m / 60; t.tm_min = m % 60;
            rlp_clock_fmt_art(art, m < 0 ? NULL : &t, h12 != 0);
            assert(art[RLP_CLOCK_ART_SIZE] == 0x7F && strlen(art) == RLP_CLOCK_ART_SIZE - 1);
            for (int r = 1; r < RLP_CLOCK_ART_ROWS; ++r) assert(art[r * (RLP_CLOCK_ART_COLS + 1) - 1] == '\n');
        }
    }
    assert(!strcmp(rlp_clock_zone(0)->name, "UTC") && rlp_clock_zone(9999) == rlp_clock_zone(0));
    for (uint32_t i = 0; i < rlp_clock_zone_count(); ++i) assert(strlen(rlp_clock_zone(i)->name) <= 11);
    puts("clock_logic: OK");
    return 0;
}
