#include "system_manager/destruct_logic.h"

#include <stddef.h>

#define DAY_MIN 1440U

bool rlp_dead_code_ok(const char *code) {
    if (!code) return false;
    uint32_t n = 0U;
    bool mixed = false;
    for (; code[n] != '\0'; ++n) {
        if (n >= RLP_DEAD_CODE_MAX || code[n] < '0' || code[n] > '9') return false;
        if (code[n] != code[0]) mixed = true;
    }
    return n >= RLP_DEAD_CODE_MIN && mixed;
}

bool rlp_dead_set_clock(rlp_dead_t *d, int64_t now) {
    if (!d || d->last_in != 0 || now < RLP_DEAD_CLOCK_MIN) return false;
    d->last_in = now - (int64_t)d->on_min * 60;
    return true;
}

uint32_t rlp_dead_left_min(const rlp_dead_t *d, int64_t now) {
    const uint32_t all = (d->days > RLP_DEAD_DAYS_MAX ? RLP_DEAD_DAYS_MAX : d->days) * DAY_MIN;
    uint32_t gone = d->on_min;
    if (d->last_in >= RLP_DEAD_CLOCK_MIN && now > d->last_in) {
        const int64_t m = (now - d->last_in) / 60;
        if (m > (int64_t)gone) gone = m > (int64_t)all ? all : (uint32_t)m;
    }
    return gone >= all ? 0U : all - gone;
}

bool rlp_dead_warn(const rlp_dead_t *d, uint32_t left_min) {
    const uint32_t fifth = d->days * DAY_MIN / 5U;
    return d->days > 0U && left_min <= (fifth > DAY_MIN ? fifth : d->days == 1U ? DAY_MIN / 2U : DAY_MIN);
}
