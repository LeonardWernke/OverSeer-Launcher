#pragma once
/* Rules of the dead man's switch. No ESP-IDF includes, so this is tested on the PC. */
#include <stdbool.h>
#include <stdint.h>

#define RLP_DEAD_DAYS_MAX  90U
#define RLP_DEAD_CODE_MIN  6U
#define RLP_DEAD_CODE_MAX  12U
#define RLP_DEAD_CLOCK_MIN 1700000000LL /* Earlier than this, the clock is not set */

typedef struct {
    uint8_t  days;     /* 0: off */
    int64_t  last_in;  /* Last check-in, seconds since 1970. 0: the clock was not set then */
    uint32_t on_min;   /* Minutes switched on since the last check-in */
} rlp_dead_t;

/* 6 to 12 digits, and not only one digit repeated. */
bool rlp_dead_code_ok(const char *code);

/* Fills in last_in as soon as the clock is set. True: it changed. */
bool rlp_dead_set_clock(rlp_dead_t *d, int64_t now);

/* Minutes left, 0 when the time is over. The larger of clock time and time switched on counts, so
 * neither a wrong clock nor a missing network stops the switch. Only valid when days > 0. */
uint32_t rlp_dead_left_min(const rlp_dead_t *d, int64_t now);

/* Time to remind the user: the last fifth, at least one day. */
bool rlp_dead_warn(const rlp_dead_t *d, uint32_t left_min);
