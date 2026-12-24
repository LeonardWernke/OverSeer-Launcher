#pragma once
/* Rules for Wi-Fi names, passwords and addresses. No ESP-IDF: tests/test_network_logic.c */
#include <stdbool.h>
#include <stdint.h>

bool rlp_netl_name_ok(const char *name); /* 1 to 32 bytes, no control characters */
bool rlp_netl_pass_ok(const char *pass); /* 8 to 63 printable ASCII characters (WPA2) */
bool rlp_netl_pin_ok(const char *pin);   /* 6 to 12 digits */
/* Marks the address as made up, not from a manufacturer, and as one for a single device. */
void rlp_netl_local_mac(uint8_t mac[6]);
/* Seconds to wait after this many wrong PINs in a row: none for the first four, then 60, 120, ... */
uint32_t rlp_netl_lock_s(uint32_t wrong);

/* Wrong PINs, counted for each device, so that one device alone cannot lock out the others. Somebody can
 * use many addresses: from the RLP_PIN_ALL-th wrong PIN on, everybody waits. Of one device only the first
 * five count there, because after them it has to wait anyway. */
#define RLP_PIN_PEERS 8U
#define RLP_PIN_ALL   20U
typedef struct {
    struct { uint32_t who; uint8_t wrong; int64_t until_us, seen_us; } peer[RLP_PIN_PEERS];
    uint8_t all; /* Saved by the caller: a restart does not give more tries */
    int64_t all_until_us;
} rlp_pin_guard_t;
void     rlp_pin_start(rlp_pin_guard_t *g, uint8_t all, int64_t now_us);
uint32_t rlp_pin_wait_s(const rlp_pin_guard_t *g, uint32_t who, int64_t now_us); /* 0: may try */
uint32_t rlp_pin_wrong(rlp_pin_guard_t *g, uint32_t who, int64_t now_us);        /* The wait from now on */
void     rlp_pin_right(rlp_pin_guard_t *g, uint32_t who);
