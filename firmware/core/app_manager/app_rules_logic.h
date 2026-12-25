#pragma once

#include <stdbool.h>
#include <stdint.h>

/* What the user chose for one app: pinned to the top of My apps, and its own answer for each radio.
 * One number per app: a key made from the name, and below it the flags. */
#define RLP_RULE_MAX      64U
#define RLP_RULE_PIN      0x01U
#define RLP_RULE_WIFI     1U /* Position of two bits: 0 = as set for all apps, 1 = allowed, 2 = blocked */
#define RLP_RULE_BT       3U
#define RLP_RULE_FLAGS    0x1FU

#define RLP_RULE_AS_SET   0U
#define RLP_RULE_ALLOW    1U
#define RLP_RULE_BLOCK    2U

/* The same for "My App", "my_app.bin" and "My-App.bin". 0 if the name has no letter or number. */
uint32_t rlp_rule_key(const char *name);
static inline uint8_t rlp_rule_radio(uint8_t flags, uint8_t at) { return (uint8_t)((flags >> at) & 3U); }
/* The app's own answer, or the setting for all apps. */
bool     rlp_rule_allows(uint8_t flags, uint8_t at, bool for_all);

uint8_t  rlp_rule_find(const uint32_t *list, uint32_t key);
/* 0 flags take the app out. In a full list, the oldest app that is not blocked makes room.
 * false: every app in the full list is blocked, and nothing changed. */
bool     rlp_rule_put(uint32_t list[RLP_RULE_MAX], uint32_t key, uint8_t flags);
