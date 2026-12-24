#pragma once
/* How long a sign-in on the web page lasts. Times in microseconds since the start. */
#include <stdbool.h>
#include <stdint.h>

#define RLP_SESSION_TTL_S 1800         /* From the last request: an open page asks every few seconds */
#define RLP_SESSION_MAX_S (8 * 3600)    /* From the sign-in */

static inline int64_t rlp_session_end(int64_t now_us) { return now_us + (int64_t)RLP_SESSION_TTL_S * 1000000LL; }
static inline int64_t rlp_session_extend(int64_t now_us, int64_t start_us) {
    const int64_t end = rlp_session_end(now_us), max = start_us + (int64_t)RLP_SESSION_MAX_S * 1000000LL;
    return end < max ? end : max;
}
static inline bool rlp_session_over(int64_t now_us, int64_t end_us) { return now_us >= end_us; }
