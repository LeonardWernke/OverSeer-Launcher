/* Rules for the hotspot, the web PIN and made-up hardware addresses. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "network_manager/network_logic.h"

int main(void) {
    char s[80];
    memset(s, 'a', sizeof(s));

    assert(!rlp_netl_name_ok(NULL) && !rlp_netl_name_ok("") && rlp_netl_name_ok("x"));
    s[32] = '\0'; assert(rlp_netl_name_ok(s));
    s[32] = 'a'; s[33] = '\0'; assert(!rlp_netl_name_ok(s));
    assert(rlp_netl_name_ok("Caf\xC3\xA9 5") && !rlp_netl_name_ok("a\nb") && !rlp_netl_name_ok("a\x7F"));

    assert(!rlp_netl_pass_ok(NULL) && !rlp_netl_pass_ok("1234567") && rlp_netl_pass_ok("12345678"));
    s[33] = 'a'; s[63] = '\0'; assert(rlp_netl_pass_ok(s));
    s[63] = 'a'; s[64] = '\0'; assert(!rlp_netl_pass_ok(s));
    assert(rlp_netl_pass_ok("with a ~ in it") && !rlp_netl_pass_ok("caf\xC3\xA9 12345") && !rlp_netl_pass_ok("1234567\t"));

    assert(!rlp_netl_pin_ok(NULL) && !rlp_netl_pin_ok("12345") && rlp_netl_pin_ok("123456"));
    assert(rlp_netl_pin_ok("123456789012") && !rlp_netl_pin_ok("1234567890123") && !rlp_netl_pin_ok("12345a"));

    for (unsigned b = 0; b < 256U; ++b) {
        uint8_t m[6] = { (uint8_t)b, 1, 2, 3, 4, 5 };
        rlp_netl_local_mac(m);
        assert((m[0] & 1U) == 0U && (m[0] & 2U) != 0U && (m[0] & 0xFCU) == (b & 0xFCU));
        assert(m[1] == 1 && m[5] == 5);
    }

    assert(rlp_netl_lock_s(0) == 0U && rlp_netl_lock_s(4) == 0U);
    assert(rlp_netl_lock_s(5) == 60U && rlp_netl_lock_s(6) == 120U && rlp_netl_lock_s(10) == 1920U);
    assert(rlp_netl_lock_s(11) == 3600U && rlp_netl_lock_s(255) == 3600U);
    enum { S = 1000000 };
    rlp_pin_guard_t g;
    rlp_pin_start(&g, 0, 0);
    /* One device alone cannot lock out another, however long it tries */
    int64_t now = 0;
    for (int i = 0; i < 4; ++i) assert(rlp_pin_wrong(&g, 1, now) == 0U);
    assert(rlp_pin_wrong(&g, 1, now) == 60U && rlp_pin_wait_s(&g, 1, now) == 60U && rlp_pin_wait_s(&g, 2, now) == 0U);
    assert(rlp_pin_wait_s(&g, 1, now + 59 * (int64_t)S + 1) == 1U && rlp_pin_wait_s(&g, 1, now + 60 * (int64_t)S) == 0U);
    for (int i = 0; i < 300; ++i) {
        now += (int64_t)rlp_pin_wait_s(&g, 1, now) * S;
        rlp_pin_wrong(&g, 1, now);
        assert(rlp_pin_wait_s(&g, 2, now) == 0U);
    }
    assert(rlp_pin_wait_s(&g, 1, now) == 3600U && g.all == 5U);
    /* The right PIN clears its own device and the count of all, not the other device */
    rlp_pin_wrong(&g, 2, now);
    rlp_pin_right(&g, 2);
    assert(g.all == 0U && rlp_pin_wait_s(&g, 1, now) == 3600U && rlp_pin_wait_s(&g, 2, now) == 0U);

    /* Many addresses: all together get 20 tries, then everybody waits, and longer each time */
    rlp_pin_start(&g, 0, now);
    for (uint32_t who = 100; who < 119; ++who) assert(rlp_pin_wrong(&g, who, now) == 0U);
    assert(rlp_pin_wrong(&g, 119, now) == 60U && rlp_pin_wait_s(&g, 5, now) == 60U);
    now += 60 * (int64_t)S;
    assert(rlp_pin_wait_s(&g, 5, now) == 0U && rlp_pin_wrong(&g, 120, now) == 120U);
    /* After a restart the wait starts again */
    const uint8_t saved = g.all;
    rlp_pin_start(&g, saved, 0);
    assert(rlp_pin_wait_s(&g, 5, 0) == 120U);
    rlp_pin_start(&g, 19, 0);
    assert(rlp_pin_wait_s(&g, 5, 0) == 0U);
    /* In the first day 48 tries, from any number of addresses */
    rlp_pin_start(&g, 0, 0);
    int tries = 0;
    for (now = 0; now < 86400 * (int64_t)S; ++tries) now += (int64_t)rlp_pin_wrong(&g, 1000U + (uint32_t)tries, now) * S;
    assert(tries == 48);
    for (int i = 0; i < 1000; ++i) rlp_pin_wrong(&g, 5000U + (uint32_t)i, now);
    assert(g.all == 255U && rlp_pin_wait_s(&g, 1, now) == 3600U);
    puts("network logic OK");
    return 0;
}
