#pragma once
/* Clock text and time zones. No ESP-IDF includes, so this is tested on the PC. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

typedef struct {
    const char *name; /* City shown on the screen */
    const char *tz;   /* POSIX rule, includes summer time */
} rlp_clock_zone_t;

/** Zone by saved number. Unknown numbers give UTC. */
const rlp_clock_zone_t *rlp_clock_zone(uint32_t idx);
uint32_t                rlp_clock_zone_count(void);

/** "14:05", or "2:05" with h12. */
void rlp_clock_fmt_time(char *out, size_t out_sz, const struct tm *t, bool h12);

/** "Tue 22 Dec 2026", with " AM" or " PM" added when h12 is set. */
void rlp_clock_fmt_date(char *out, size_t out_sz, const struct tm *t, bool h12);

/** Large digits drawn with '#': 7 lines of 25 characters. t = NULL gives "--:--". */
#define RLP_CLOCK_ART_COLS 25
#define RLP_CLOCK_ART_ROWS 7
#define RLP_CLOCK_ART_SIZE ((RLP_CLOCK_ART_COLS + 1) * RLP_CLOCK_ART_ROWS)
void rlp_clock_fmt_art(char out[RLP_CLOCK_ART_SIZE], const struct tm *t, bool h12);
