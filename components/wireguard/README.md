# WireGuard

From https://github.com/esphome-libs/wireguard, commit `d28ada53064ef1dc5a28395be370eb01fc7b4a1b` (BSD-3-Clause, see
`LICENSE`). `refc/x25519.c` and `refc/x25519.h` are from https://github.com/trombik/esp_wireguard (MIT, see
`refc/x25519-license.txt`).

Changed here:

- `crypto.h` uses `refc/x25519.c` and not libsodium, which is much larger.
- `wireguard-platform.c` is new and small.
- The packet size is 1380 and not 1420.
- The start code (`esp_wireguard.c`) is left out. `firmware/core/network_manager/vpn.c` does that.

"WireGuard" is a registered trademark of Jason A. Donenfeld.
