#include "app_manager/app_rules_logic.h"

#include <string.h>

static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

uint32_t rlp_rule_key(const char *name) {
    if (!name) return 0U;
    size_t len = strlen(name);
    if (len > 4U && name[len - 4U] == '.' && low(name[len - 3U]) == 'b' && low(name[len - 2U]) == 'i' &&
        low(name[len - 1U]) == 'n') len -= 4U;
    uint32_t h = 2166136261U;
    bool any = false;
    for (size_t i = 0; i < len; ++i) {
        const char c = low(name[i]);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) continue;
        h = (h ^ (uint8_t)c) * 16777619U;
        any = true;
    }
    if (!any) return 0U;
    h = (h ^ (h >> 27)) & ~RLP_RULE_FLAGS;
    return h ? h : RLP_RULE_FLAGS + 1U;
}

bool rlp_rule_allows(uint8_t flags, uint8_t at, bool for_all) {
    const uint8_t v = rlp_rule_radio(flags, at);
    return v == RLP_RULE_AS_SET ? for_all : v == RLP_RULE_ALLOW;
}

static int at_of(const uint32_t *list, uint32_t key) {
    for (int i = 0; key != 0U && i < (int)RLP_RULE_MAX; ++i) {
        if ((list[i] & ~RLP_RULE_FLAGS) == key) return i;
    }
    return -1;
}

uint8_t rlp_rule_find(const uint32_t *list, uint32_t key) {
    const int i = at_of(list, key);
    return i < 0 ? 0U : (uint8_t)(list[i] & RLP_RULE_FLAGS);
}

static void take_out(uint32_t *list, int i) {
    memmove(&list[i], &list[i + 1], (RLP_RULE_MAX - 1U - (unsigned)i) * sizeof(*list));
    list[RLP_RULE_MAX - 1U] = 0U;
}

bool rlp_rule_put(uint32_t list[RLP_RULE_MAX], uint32_t key, uint8_t flags) {
    if (key == 0U) return false;
    flags &= RLP_RULE_FLAGS;
    int i = at_of(list, key);
    if (i >= 0) {
        if (flags) list[i] = key | flags;
        else take_out(list, i);
        return true;
    }
    if (!flags) return true;
    if (list[RLP_RULE_MAX - 1U] != 0U) {
        for (i = 0; i < (int)RLP_RULE_MAX; ++i) {
            const uint8_t f = (uint8_t)(list[i] & RLP_RULE_FLAGS);
            if (rlp_rule_radio(f, RLP_RULE_WIFI) != RLP_RULE_BLOCK && rlp_rule_radio(f, RLP_RULE_BT) != RLP_RULE_BLOCK) break;
        }
        if (i == (int)RLP_RULE_MAX) return false;
        take_out(list, i);
    }
    for (i = 0; list[i] != 0U; ++i) { }
    list[i] = key | flags;
    return true;
}
