# KNOWN_ISSUES.md

1. **Self-signed HTTPS certificate & manual fingerprint check:** The Web UI runs over HTTPS on port 443, so traffic is encrypted, but the per-device certificate is self-signed. Browsers display a warning, and comparing the fingerprint against `Cert: AB:CD:...` on the LCD **Web access** screen is manual.
2. **6-digit Admin PIN:** Authentication uses a 6-digit PIN with a RAM-backed rate limit (5 failures / 60 s lockout, resets on reboot). Do not expose the device to the public internet.
3. **Unencrypted flash (physical access):** ESP32 Secure Boot v2 and Flash Encryption are **not enabled** because they burn irreversible eFuses. Anyone with physical access to the board can read flash contents (Wi-Fi passwords, GitHub PAT, TLS private key, trusted public key). See [KEY_PROVISIONING.md](KEY_PROVISIONING.md).
   - `Backup Config` stores the whole configuration, including Wi-Fi passwords, in `/storage/config_backup.bin`. `Forget` and `Defaults` do not change that file, and deleted settings can stay in flash until the space is reused. **Wipe Device** erases both.
4. **No runtime key-revocation UI/API:** `rlp_crypto_revoke_key()` and `rlp_crypto_verify_key_rotation()` exist in `crypto_verify.c`, but neither is wired to the LCD, Web UI, or OTA flow. Only one active public key is supported at a time. See [KEY_PROVISIONING.md](KEY_PROVISIONING.md).
5. **Wall-clock `1800 s` session TTL expiry:** Code-verified and immediate logout tested live; not waited 30 minutes interactively.
6. **Turned pictures:** the size fix knows one kind of program code (Tactility 0.7). **Turn new apps** knows the ILI9341 setup of TFT_eSPI, LovyanGFX, Arduino_GFX, Adafruit and ESP-IDF; 36 of 40 app files had it. Signed apps are never changed. An app drawn for an upright screen cannot be made wide from outside.
7. **Board configured repository:** Older boards may still have `RLPhantom24` saved in NVS (safe: `auto_check_updates` forced to `0` and all checks blocked with `Blocked: RLPhantom24`). Reconfigure to your release repository under **REPOSITORY** if needed.
8. **No onboard battery fuel gauge / ADC divider** on `ESP32-2432S024R` (`PWR:USB`).
9. **Display `ID4` (`0xD3`) reads `0x000000`** on this CYD unit (write-only panel works normally).
10. **Running apps:** while an app runs, OverSeer does not. It cannot show the screen of the app on the web page.
11. **Completed milestone (for reference):** The release signing key (of this project) was approved on hardware and the full signed OTA drill passed on `2026-12-22`. See [HARDWARE_DRILLS.md](HARDWARE_DRILLS.md).
