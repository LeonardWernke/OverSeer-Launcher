#include "network_manager/network_logic.h"

#include <string.h>

bool rlp_netl_name_ok(const char *name) {
    if (!name) return false;
    const size_t n = strlen(name);
    if (n < 1U || n > 32U) return false;
    for (size_t i = 0; i < n; ++i) {
        if ((unsigned char)name[i] < 0x20U || name[i] == 0x7F) return false;
    }
    return true;
}

bool rlp_netl_pass_ok(const char *pass) {
    if (!pass) return false;
    const size_t n = strlen(pass);
    if (n < 8U || n > 63U) return false;
    for (size_t i = 0; i < n; ++i) {
        if (pass[i] < 0x20 || pass[i] > 0x7E) return false;
    }
    return true;
}

bool rlp_netl_pin_ok(const char *pin) {
    if (!pin) return false;
    const size_t n = strlen(pin);
    return n >= 6U && n <= 12U && strspn(pin, "0123456789") == n;
}

void rlp_netl_local_mac(uint8_t mac[6]) {
    mac[0] = (uint8_t)((mac[0] & 0xFCU) | 0x02U);
}

uint32_t rlp_netl_lock_s(uint32_t wrong) {
    if (wrong < 5U) return 0U;
    const uint32_t step = wrong - 5U;
    return step >= 6U ? 3600U : 60U << step;
}

static int pin_peer(const rlp_pin_guard_t *g, uint32_t who) {
    for (int i = 0; i < (int)RLP_PIN_PEERS; ++i) if (g->peer[i].wrong > 0U && g->peer[i].who == who) return i;
    return -1;
}

static uint32_t left_s(int64_t until_us, int64_t now_us) {
    return until_us > now_us ? (uint32_t)((until_us - now_us + 999999LL) / 1000000LL) : 0U;
}

static uint32_t all_lock_s(uint8_t all) { return all < RLP_PIN_ALL ? 0U : rlp_netl_lock_s(all - RLP_PIN_ALL + 5U); }

void rlp_pin_start(rlp_pin_guard_t *g, uint8_t all, int64_t now_us) {
    memset(g, 0, sizeof(*g));
    g->all = all;
    g->all_until_us = now_us + (int64_t)all_lock_s(all) * 1000000LL;
}

uint32_t rlp_pin_wait_s(const rlp_pin_guard_t *g, uint32_t who, int64_t now_us) {
    const int i = pin_peer(g, who);
    const uint32_t all = left_s(g->all_until_us, now_us), own = i < 0 ? 0U : left_s(g->peer[i].until_us, now_us);
    return own > all ? own : all;
}

uint32_t rlp_pin_wrong(rlp_pin_guard_t *g, uint32_t who, int64_t now_us) {
    int i = pin_peer(g, who);
    if (i < 0) { /* A free place, or that of the device not seen for the longest time */
        i = 0;
        for (int k = 0; k < (int)RLP_PIN_PEERS; ++k) {
            if (g->peer[k].wrong == 0U) { i = k; break; }
            if (g->peer[k].seen_us < g->peer[i].seen_us) i = k;
        }
        memset(&g->peer[i], 0, sizeof(g->peer[i]));
        g->peer[i].who = who;
    }
    if (g->peer[i].wrong < UINT8_MAX) g->peer[i].wrong++;
    g->peer[i].seen_us = now_us;
    g->peer[i].until_us = now_us + (int64_t)rlp_netl_lock_s(g->peer[i].wrong) * 1000000LL;
    if (g->peer[i].wrong <= 5U && g->all < UINT8_MAX) {
        g->all++;
        g->all_until_us = now_us + (int64_t)all_lock_s(g->all) * 1000000LL;
    }
    return rlp_pin_wait_s(g, who, now_us);
}

void rlp_pin_right(rlp_pin_guard_t *g, uint32_t who) {
    const int i = pin_peer(g, who);
    if (i >= 0) memset(&g->peer[i], 0, sizeof(g->peer[i]));
    g->all = 0;
    g->all_until_us = 0;
}
