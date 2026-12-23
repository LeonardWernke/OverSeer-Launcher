# KNOWN_ISSUES.md

1. **Self-signed HTTPS certificate & manual fingerprint check:** The Web UI runs over HTTPS on port 443, so traffic is encrypted, but the per-device certificate is self-signed. Browsers display a warning, and comparing the fingerprint against `Cert: AB:CD:...` on the LCD **Web access** screen is manual.
2. **PIN:** the web page is protected by a PIN of 6 to 12 digits. The fifth wrong PIN in a row locks sign-in for 60 s, and each further one doubles the wait, up to an hour. After a restart the wait starts again. It ends with a new PIN at the screen. Anyone on the network can cause the lock. Do not expose the device to the public internet.
3. **Unencrypted flash (physical access):** ESP32 Secure Boot v2 and Flash Encryption are **not enabled** because they burn irreversible eFuses. Anyone with physical access to the board can read flash contents (Wi-Fi passwords, GitHub PAT, TLS private key, trusted public key). See [KEY_PROVISIONING.md](KEY_PROVISIONING.md).
   - Deleted settings can stay in flash until the space is reused. **Wipe Device** erases them.
4. **One signing key at a time:** **Settings > Launcher update > Remove key** deletes and refuses the trusted key. The same key cannot be approved again afterwards, except after **Wipe Device**. `rlp_crypto_verify_key_rotation()` is not used. See [KEY_PROVISIONING.md](KEY_PROVISIONING.md).
5. **Wall-clock `1800 s` session TTL expiry:** Code-verified and immediate logout tested live; not waited 30 minutes interactively.
6. **Turned pictures:** the size fix knows one kind of program code (Tactility 0.7). **Turn new apps** knows the ILI9341 setup of TFT_eSPI, LovyanGFX, Arduino_GFX, Adafruit and ESP-IDF; 36 of 40 app files had it. Signed apps are never changed. An app drawn for an upright screen cannot be made wide from outside.
7. **Running apps:** while an app runs, OverSeer does not. It cannot show the screen of the app on the web page.
8. **Other boards are not tested on hardware.** They build, and their pins come from a project that supports them. Wrong colours can be corrected at **Settings > Advanced > Screen colors**. See [HARDWARE_COMPATIBILITY.md](HARDWARE_COMPATIBILITY.md).
9. **Large apps and display fixes** work only on the `ESP32-2432S024R`.
10. **Private address:** a router that lets in only known hardware addresses, or gives a fixed IP address by it, sees a new device. Switch it off for such networks, or add the new address in the router. A network with a hidden name still makes the board call that name.
11. **Slow Wi-Fi join after RESET or a power cut:** the board cannot sign off from the router then. A router with WPA3 can refuse it for a moment, because it still counts it as connected. The board tries again by itself. In tests the join took 5 to 7 seconds after the start, and in single cases longer.
12. **Tactility:** 0.7.0 is the last version for boards without extra memory (PSRAM), so also for this one. OverSeer corrects its picture and gives it your touch calibration during the install. Install it again if it was installed with 2.1.1 or older. A reported restart loop did not appear again in our tests.
13. **Upright picture:** only OverSeer itself turns. Installed apps draw as their authors made them.
14. **Slight flicker:** if it also shows inside apps, OverSeer is not the cause: apps run alone and with full, steady light. Try another USB cable or charger first.
15. **Picks:** SquachWatch, CYD Guard and H@N Game Boy have a build for this board, but nobody here has run them on it yet.
