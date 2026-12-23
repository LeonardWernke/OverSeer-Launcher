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
    puts("network logic OK");
    return 0;
}
