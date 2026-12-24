# SECURITY_MODEL.md — OverSeer Foundation v1.0

## Threat Model & Boundaries
- **In scope:** Unauthorized LAN Web UI access, passive eavesdropping on the LAN, spoofed/corrupted/downgraded OTA firmware, compromised/revoked signing keys, accidental cross-repo updates (`RLPhantom24`), captive-portal HTTP injection, interrupted writes/power loss, accidental deletion of critical system files, and leaving credentials behind when giving away a board.
- **Out of scope / deferred:** Physical attacker with UART/SPI flash access. ESP32 Secure Boot v2 and Flash Encryption are **NOT enabled** because they burn irreversible eFuses; flash contents are readable with physical access. See [KEY_PROVISIONING.md](KEY_PROVISIONING.md). Do not expose the device to the public internet.

## Transport & Remaining Limits (Honesty)
- **HTTPS on port 443:** The embedded `esp_https_server` serves the entire Web UI and API over TLS using a per-device self-signed ECDSA P-256 certificate (`rlp_tls` NVS namespace, generated with mbedTLS entropy + `ctr_drbg` while Wi-Fi runs). TLS session tickets are off. The server never falls back to plain HTTP.
- **Port 80 redirect only:** A second tiny HTTP server on port 80 only responds `301 Moved Permanently` to `https://<device-ip>/` using the IP from `rlp_net_get_status()` (never from the `Host` header). It reads no bodies and exposes no API.
- **Remaining limits:**
  - The certificate is **self-signed**, so browsers show a security warning.
  - Checking the certificate fingerprint (`Cert: AB:CD:...` on the LCD **Web access** screen) is **manual**.
  - Admin access relies on a **6-digit PIN** (or up to 12 digits; from the fifth wrong one in a row a lock of 60 s that doubles up to an hour; in RAM, resets on reboot).
  - **Flash contents are readable with physical access** (Secure Boot v2 and Flash Encryption are off).

## Controls Implemented
1. **Firmware Authenticity & Integrity:**
   - Outbound HTTPS with Mozilla CA bundle (`MAX_CERTS=200`, SNTP time sync, no insecure bypasses).
   - `Content-Type: text/html` rejected on JSON endpoints (captive-portal protection).
   - `manifest.json` validated pre-flash (board, hardware rev, bootloader major, `min_fw_version`, channel, downgrade, OTA size, 64-hex SHA-256, safe filenames).
   - ECDSA P-256 (`secp256r1`) DER signature checked over raw binary SHA-256 via `mbedTLS`. Checksums alone are never treated as authenticity.
   - With a trusted key, OTA is strictly **fail-closed**: revoked key, missing `manifest.json`, missing `.sig`, or failed signature fetch aborts before any network or flash work. Installation proceeds only when `rlp_crypto_verify_ecdsa()` returns `RLP_SIG_VERIFIED`.
   - **Without a trusted key** nothing proves who made an update. The board shows a warning with the repository of the file, and only a touch on **Install anyway** at the board starts it (`no_key_ok`). The web page cannot. Manifest and SHA-256 are still required, but they come from the same place as the file, so they protect against errors, not against a fake. **Risk:** whoever controls the repository can then run code on the board. Approve a key to close this.
   - `manifest.json` itself is not signed. After signature verification, the version embedded in the signed image must equal the manifest version, so an old signed binary cannot be replayed under a newer manifest.
   - `RLP_SIG_REVOKED_KEY` blocks updates signed by keys listed in NVS `rlp_keys/revoked` (note: no UI/API exists yet to populate that list at runtime; see [KEY_PROVISIONING.md](KEY_PROVISIONING.md)).
2. **Protected Key Provisioning & Trust-Reset Protection:**
   - Web UI `POST /api/pubkey` validates P-256 curve strictly, blocks revoked keys, blocks duplicate active keys, and writes atomically via `/storage/pending_pub.tmp` -> `pending_pub.pem`.
   - Active `/storage/release_pub.pem` can **only** be replaced via physical LCD **Approve** under **Settings > Launcher update**.
   - Approval performs a non-destructive backup swap (`release_pub.pem` -> `release_pub.bak` first); `rlp_crypto_recover_key_files()` restores `release_pub.bak` if power fails mid-swap.
   - Normal OTA firmware updates never modify `/storage/release_pub.pem`.
3. **Web UI Authorization & Headers:**
   - Per-boot random 6-digit Admin PIN (`esp_fill_random()`), or optional custom PIN of 6 to 12 digits in `rlp_sec/web_pin`, displayed only on the physical LCD (**Settings > Web access**). The PIN is **never** printed on serial/UART0, persisted to `boot.log`, or returned by any API.
   - `POST /api/auth` issues 128-bit random `token` + `csrf` (`1800 s` TTL, max 2 sessions, constant-time compare).
   - Rate limiter locks `POST /api/auth` (`HTTP 429`) for `60 s` after the fifth wrong PIN in a row, and twice as long after each further one, up to an hour (count kept in NVS: after a reboot the wait starts again).
   - Sensitive `GET`s (`/api/logs`, `/api/diag`, `/api/files`, `/api/wifi`, `/api/gh/releases`) require `X-RLP-Token`; ALL state-changing `POST`s require both `X-RLP-Token` and `X-RLP-CSRF`.
   - `GET /api/status` without a valid session returns `200` with only `{authRequired, locked: true, version, theme}`.
   - HTML responses set `Cache-Control: no-store`, `X-Content-Type-Options: nosniff`, `X-Frame-Options: DENY`, and `Referrer-Policy: no-referrer`.
   - Dynamic Web UI lists use DOM APIs and `data-*` attributes with delegated `addEventListener` handlers instead of inline `onclick` strings.
   - Path traversal (`..`, `/`, `\`), oversized request bodies, malformed JSON, and protected-file deletions are rejected.
4. **Stored Credentials & Physical Wipe:**
   - Optional GitHub PAT and custom Web PIN live in isolated NVS namespace `rlp_sec` (write-only, omitted from backups/logs/API).
   - Wi-Fi driver storage is forced to `WIFI_STORAGE_RAM`, and any legacy `nvs.net80211` namespace is erased once before `esp_wifi_init()`.
   - **`Wipe Device (SD kept)`** exists **only** on the physical LCD (**Settings > Advanced**, two-tap confirmation, never exposed in the Web UI). It refuses during a firmware download, erases and verifies `nvs`, `seerfs` and the app space (installed app and its data), leaves `otadata`, the launcher slot, `phy_init`, and the SD card untouched, and restarts.
   - **Self-destruct** (`destruct.c`) is off until a code is set at the screen. The code is stored as salted PBKDF2-HMAC-SHA256 (4096 rounds). Each try is saved to flash before it is checked, so a power cut gives no extra tries; after five wrong ones it locks for 60 s, doubling up to an hour.
   - `POST /api/destruct` needs a session, the CSRF token and the code, and `fire` also needs **Web page may erase**, which only the screen can set. The web server cannot start the wipe itself: it sets a request that the UI task carries out.
   - **Lock:** a flag in the same record. `lock` over the web needs a session and the CSRF token but no code; `unlock` needs the code too and counts wrong tries in the same way. While the board is locked, every other request of the web page is refused at one place (`require_auth()`), `ui_open_view()` opens nothing but the lock screen, and `rlp_update_start_other_slot()` refuses to start an app. The flag is read before the first screen in every start mode.
   - **Disable after erase** erases the first sector of both app slots as the last step, after the mark outside NVS is gone, so a newly flashed board is not erased again. No eFuse is written.
   - The wipe also deletes `/overseer`, `/firmware` and `/launcher` on the SD card. Files in `/overseer` and files up to 64 KB elsewhere are overwritten with zeros first. With **Erase whole SD card**, the card also gets an erase command for all sectors, samples are read back, and a new file system is made. A mark outside NVS lets it go on after a power loss.
   - **Limits:** the lock protects the launcher, not the flash: over USB the board can be read, erased and flashed, and the SD card can be taken out. A short code can be guessed offline by someone who copied the flash. The dead man's switch runs only in the launcher. Its clock comes from unauthenticated NTP: someone who controls the network can move the clock forward and start the 15 minute countdown early, or keep it back, in which case only the time switched on counts.
   - **Live screen** (`live_view.c`): `GET /api/screen` needs a session, `POST /api/input` also the CSRF token, and the setting for both can only be changed at the board. Taps from the web page are marked. What the web page must not do (unsigned apps, keys, wipe, calibration, self-destruct) checks that mark with `ui_at_board()`. No picture is sent while a password field has text or a self-destruct screen is open, and those screens ignore web input.
   - **Search and downloads:** the page may contact only the board, `api.launcherhub.net` and `api.github.com` (Content-Security-Policy). Names from outside go through `textContent`. The board itself checks every download again: `https://` only, a plain file name with an ending from a fixed list (`rlp_dll_file_ok()`), always into `/downloads`, never over an existing file. The same check applies to the download list on the card. Installing still needs **Unsigned apps**.
   - **App monitor** (`monitor/`): added only when the owner switched it on. It runs in RTC memory as a non-maskable interrupt, takes nothing from the network and accepts six single letters over USB. Whoever holds the cable can see the picture and end the app; they could flash the board, too. It is no protection against a hostile app: an app has full access to the chip and could remove the monitor. RESET is the way out then.
   - **Wi-Fi module** (`app_net/`): added only when the owner chose it. It listens on port 8089 in the network of the app. The picture and the six letters need a key of 132 random bits, which is new for each install, stands in the app's flash and is shown to the signed-in owner. The connection is plain HTTP: whoever can read the traffic in that network can read the picture and the key. The app itself can read the key, too.
   - **`scripts/app_screen.py`** listens on `127.0.0.1`. With `--lan` it listens in the network, without encryption. The stream and every command need a random key in a request header, so other web sites cannot use them.
   - Default repository is empty (`""`/`""`), `auto_check_updates` defaults to `0`, and `RLPhantom24` is explicitly blocked.
5. **SD Card Firmware Installs & Unsigned Apps:**
   - SD installs write only to the inactive app slot, never change the boot slot automatically, and run in a dedicated task with atomic mutual exclusion against GitHub OTA and device wipe.
   - The `.sig` file (max `128 B`) is read into RAM first. SHA-256 is computed by reading written bytes back **from flash** so swapping the SD card cannot bypass verification.
   - A file with a `.sig` that fails verification is **always refused**, even when unsigned apps are allowed. Refusal or cancel after writing began erases the first sector of the inactive slot so a partial image cannot boot.
   - **`Unsigned apps`** (`rlp_sec/sd_unsign`) defaults to **OFF**, can only be changed on the physical LCD (two-tap confirmation to turn ON), and is cleared to **OFF** by **Defaults**. The Web API is read-only for slots, SD installs, and `allowUnsigned`.
   - **Risk:** Unsigned or third-party apps execute with **full access to the board**, including saved Wi-Fi passwords, the GitHub PAT, signing keys, and the TLS private key. See [APPS_AND_SLOTS.md](APPS_AND_SLOTS.md).
