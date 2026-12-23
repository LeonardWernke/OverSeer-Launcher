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
