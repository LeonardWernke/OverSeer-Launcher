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
