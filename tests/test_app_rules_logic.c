#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "app_manager/app_rules_logic.h"

int main(void) {
    const uint32_t k = rlp_rule_key("My App");
    assert(k != 0U && (k & RLP_RULE_FLAGS) == 0U);
    assert(k == rlp_rule_key("my_app.bin") && k == rlp_rule_key("My-App.BIN"));
    assert(k != rlp_rule_key("My App 2") && k != rlp_rule_key("My Ap"));
    assert(rlp_rule_key("") == 0U && rlp_rule_key(NULL) == 0U && rlp_rule_key("--.bin") == 0U && rlp_rule_key(".bin") != 0U);

    const uint8_t block_wifi = RLP_RULE_BLOCK << RLP_RULE_WIFI, allow_bt = RLP_RULE_ALLOW << RLP_RULE_BT;
    assert(!rlp_rule_allows(block_wifi, RLP_RULE_WIFI, true) && rlp_rule_allows(block_wifi, RLP_RULE_BT, true));
    assert(rlp_rule_allows(allow_bt, RLP_RULE_BT, false) && !rlp_rule_allows(allow_bt, RLP_RULE_WIFI, false));
    assert(!rlp_rule_allows(3U << RLP_RULE_WIFI, RLP_RULE_WIFI, true)); /* Damaged: blocked */

    uint32_t l[RLP_RULE_MAX] = { 0 };
    assert(rlp_rule_find(l, k) == 0U && rlp_rule_find(l, 0U) == 0U && !rlp_rule_put(l, 0U, 1U));
    assert(rlp_rule_put(l, k, RLP_RULE_PIN | block_wifi) && rlp_rule_find(l, k) == (RLP_RULE_PIN | block_wifi));
    assert(rlp_rule_put(l, k, RLP_RULE_PIN) && rlp_rule_find(l, k) == RLP_RULE_PIN && l[1] == 0U);
    assert(rlp_rule_put(l, k, 0U) && l[0] == 0U && rlp_rule_put(l, k, 0U) && l[0] == 0U);

    /* Full: a blocked app never makes room, the oldest other one does */
    char n[16];
    for (unsigned i = 0; i < RLP_RULE_MAX; ++i) {
        snprintf(n, sizeof(n), "app%u", i);
        assert(rlp_rule_put(l, rlp_rule_key(n), i == 0U ? block_wifi : RLP_RULE_PIN));
    }
    assert(rlp_rule_put(l, k, block_wifi) && rlp_rule_find(l, k) == block_wifi);
    assert(rlp_rule_find(l, rlp_rule_key("app0")) == block_wifi && rlp_rule_find(l, rlp_rule_key("app1")) == 0U);
    assert(rlp_rule_find(l, rlp_rule_key("app2")) == RLP_RULE_PIN);
    for (unsigned i = 0; i < RLP_RULE_MAX; ++i) l[i] = (l[i] & ~RLP_RULE_FLAGS) | block_wifi;
    uint32_t was[RLP_RULE_MAX];
    memcpy(was, l, sizeof(l));
    assert(!rlp_rule_put(l, rlp_rule_key("one more"), RLP_RULE_PIN) && memcmp(was, l, sizeof(l)) == 0);
    puts("test_app_rules_logic: OK");
    return 0;
}
