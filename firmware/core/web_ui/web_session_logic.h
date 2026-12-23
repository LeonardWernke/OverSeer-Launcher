#pragma once
/* How long a sign-in on the web page lasts. Times in microseconds since the start. */
#include <stdbool.h>
#include <stdint.h>

#define RLP_SESSION_TTL_S 1800

static inline int64_t rlp_session_end(int64_t now_us) { return now_us + (int64_t)RLP_SESSION_TTL_S * 1000000LL; }
static inline bool rlp_session_over(int64_t now_us, int64_t end_us) { return now_us >= end_us; }
