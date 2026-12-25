# Security model — OverSeer Foundation v1.0

## Threat model & boundaries
- **In scope:** Unauthorized LAN Web UI access, passive eavesdropping on the LAN, spoofed/corrupted/downgraded OTA firmware, compromised/revoked signing keys, accidental cross-repo updates (`RLPhantom24`), captive-portal HTTP injection, interrupted writes/power loss, accidental deletion of critical system files, and leaving credentials behind when giving away a board.
- **Out of scope / deferred:** Physical attacker with UART/SPI flash access. ESP32 Secure Boot v2 and Flash Encryption are **NOT enabled** because they burn irreversible eFuses; flash contents are readable with physical access. The optional [secrets vault](#secrets-vault) encrypts saved secrets, within the limits listed there. See [KEY_PROVISIONING.md](KEY_PROVISIONING.md). Do not expose the device to the public internet.

## Transport & remaining limits (honesty)
- **HTTPS on port 443:** The embedded `esp_https_server` serves the entire Web UI and API over TLS using a per-device self-signed ECDSA P-256 certificate (`rlp_tls` NVS namespace, generated with mbedTLS entropy + `ctr_drbg` while Wi-Fi runs). TLS session tickets are off. The server never falls back to plain HTTP.
- **Port 80 redirect only:** A second tiny HTTP server on port 80 only responds `301 Moved Permanently` to `https://<device-ip>/` using the IP from `rlp_net_get_status()` (never from the `Host` header). It reads no bodies and exposes no API.
- **Remaining limits:**
  - The certificate is **self-signed**, so browsers show a security warning.
  - Checking the certificate fingerprint (`Cert: AB:CD:...` on the LCD **Web access** screen) is **manual**.
  - Admin access relies on a **6-digit PIN** (or up to 12 digits; the fifth wrong one in a row locks that device out for 60 s, doubling up to an hour; all devices together have 20 tries; the PIN is in RAM and changes on reboot).
  - **Flash contents are readable with physical access** (Secure Boot v2 and Flash Encryption are off). With the [secrets vault](#secrets-vault) on, the saved secrets in it are encrypted.

## Controls implemented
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
   - Active `/storage/release_pub.pem` can **only** be replaced via physical LCD **Approve** under **Settings > System > Launcher update**.
   - Approval performs a non-destructive backup swap (`release_pub.pem` -> `release_pub.bak` first); `rlp_crypto_recover_key_files()` restores `release_pub.bak` if power fails mid-swap.
   - Normal OTA firmware updates never modify `/storage/release_pub.pem`.
3. **Web UI Authorization & Headers:**
   - Per-boot random 6-digit Admin PIN (`rlp_vault_fill_random()`), or optional custom PIN of 6 to 12 digits in `rlp_sec/web_pin`, displayed only on the physical LCD (**Settings > Connection > Web access**). The PIN is **never** printed on serial/UART0, persisted to `boot.log`, or returned by any API.
   - `POST /api/auth` issues 128-bit random `token` + `csrf` (`1800 s` TTL, max 2 sessions, constant-time compare).
   - Rate limiter locks `POST /api/auth` (`HTTP 429`) for one IP address for `60 s` after its fifth wrong PIN in a row, and twice as long after each further one, up to an hour (8 addresses, in RAM). From the 20th wrong PIN of all addresses together, everybody waits in the same way. That count is kept in NVS, so after a reboot the wait starts again. More addresses give at most 48 tries on the first day and 24 on each further one.
   - Sensitive `GET`s (`/api/logs`, `/api/diag`, `/api/files`, `/api/wifi`, `/api/gh/releases`) require `X-RLP-Token`; ALL state-changing `POST`s require both `X-RLP-Token` and `X-RLP-CSRF`.
   - `GET /api/status` without a valid session returns `200` with only `{authRequired, locked: true, version, theme}`.
   - HTML responses set `Cache-Control: no-store`, `X-Content-Type-Options: nosniff`, `X-Frame-Options: DENY`, and `Referrer-Policy: no-referrer`.
   - Dynamic Web UI lists use DOM APIs and `data-*` attributes with delegated `addEventListener` handlers instead of inline `onclick` strings.
   - Path traversal (`..`, `/`, `\`), oversized request bodies, malformed JSON, and protected-file deletions are rejected.
4. **Stored Credentials & Physical Wipe:**
   - Optional GitHub PAT and custom Web PIN live in isolated NVS namespace `rlp_sec` (write-only, omitted from backups/logs/API).
   - Wi-Fi driver storage is forced to `WIFI_STORAGE_RAM`, and any legacy `nvs.net80211` namespace is erased once before `esp_wifi_init()`.
   - **Wipe device** exists **only** on the physical LCD (**Settings > Security**, two-tap confirmation, never exposed in the Web UI). It refuses during a firmware download, erases and verifies `nvs`, `seerfs` and the app space (installed app and its data), leaves `otadata`, the launcher slot, `phy_init`, and the SD card untouched, and restarts.
   - **Self-destruct** (`destruct.c`) is off until a code is set at the screen. The code is stored as salted PBKDF2-HMAC-SHA256 (4096 rounds). Each try is saved to flash before it is checked, so a power cut gives no extra tries; after five wrong ones it locks for 60 s, doubling up to an hour.
   - `POST /api/destruct` needs a session, the CSRF token and the code, and `fire` also needs **Web page may erase**, which only the screen can set. The web server cannot start the wipe itself: it sets a request that the UI task carries out.
   - **Lock:** a flag in the same record. `lock` over the web needs a session and the CSRF token but no code; `unlock` needs the code too and counts wrong tries in the same way. While the board is locked, every other request of the web page is refused at one place (`require_auth()`), `ui_open_view()` opens nothing but the lock screen, and `rlp_update_start_other_slot()` refuses to start an app. The flag is read before the first screen in every start mode.
   - **Disable after erase** erases the first sector of both app slots as the last step, after the mark outside NVS is gone, so a newly flashed board is not erased again. No eFuse is written.
   - The wipe also deletes `/overseer`, `/firmware` and `/launcher` on the SD card. Files in `/overseer` and files up to 64 KB elsewhere are overwritten with zeros first. With **Erase whole SD card**, the card also gets an erase command for all sectors, samples are read back, and a new file system is made. A mark outside NVS lets it go on after a power loss.
   - **Limits:** the lock protects the launcher, not the flash: over USB the board can be read, erased and flashed, and the SD card can be taken out. A short code can be guessed offline by someone who copied the flash. The dead man's switch runs only in the launcher. Its clock comes from unauthenticated NTP: someone who controls the network can move the clock forward and start the 15 minute countdown early, or keep it back, in which case only the time switched on counts.
   - **Live screen** (`live_view.c`): `GET /api/screen` needs a session, `POST /api/input` also the CSRF token, and the setting for both can only be changed at the board. Taps from the web page are marked. What the web page must not do (unsigned apps, keys, wipe, calibration, self-destruct) checks that mark with `ui_at_board()`. No picture is sent while a password field has text or a self-destruct screen is open, and those screens ignore web input.
   - **Search and downloads:** the page may contact only the board, `api.launcherhub.net` and `api.github.com` (Content-Security-Policy). Names from outside go through `textContent`. The board itself checks every download again: `https://` only, a plain file name with an ending from a fixed list (`rlp_dll_file_ok()`), always into `/downloads`, never over an existing file. The same check applies to the download list on the card. Installing still needs **Unsigned apps**.
   - **Files over USB** (`usb_files.c`): a board with a screen asks for each session, and leaving the question is a no. Without a screen nothing asks, because the cable has the console anyway. A locked board, a closed vault and the grace period of the self-destruct refuse it. Paths outside the SD card are refused. The cable is not encrypted.
   - **Programs on the SD card** (`parts.c`): OverSeer reads them into memory, compares the SHA-256 that is part of the launcher, and only then uses them. A changed file is not used.
   - **App monitor** (`monitor/`): added only when the owner switched it on. It runs in RTC memory as a non-maskable interrupt, takes nothing from the network and accepts six single letters over USB, and positions of a finger if **Apps: Touch** was on during the install. Whoever holds the cable can see the picture, end the app and with touch use it; they could flash the board, too. It is no protection against a hostile app: an app has full access to the chip and could remove the monitor. RESET is the way out then.
   - **Wi-Fi module** (`app_net/`): added only when the owner chose it. It listens on port 8089 in the network of the app. The picture and the six letters need a key of 132 random bits, which is new for each install, stands in the app's flash and is shown to the signed-in owner. Each viewer gets a session key (HChaCha20 of the key and 16 random bytes of the module, used once), and picture and letters go through ChaCha20-Poly1305 (`app_net/crypt.h`). The key itself is never sent, and recorded requests do nothing when sent again. The page comes over plain HTTP: whoever can only read the traffic learns nothing but its amount and timing, but whoever can change it could send another page and get the key. A recording can be read later by somebody who gets the key, for example from the app's flash. The app itself can read the key, too.
   - **`scripts/app_screen.py`** listens on `127.0.0.1`. With `--lan` it listens in the network. The picture and the commands are encrypted with the key in the address, the page itself is not. The stream and every command need a random key in a request header, so other web sites cannot use them.
   - Default repository is empty (`""`/`""`), `auto_check_updates` defaults to `0`, and `RLPhantom24` is explicitly blocked.
5. **SD Card Firmware Installs & Unsigned Apps:**
   - SD installs write only to the inactive app slot, never change the boot slot automatically, and run in a dedicated task with atomic mutual exclusion against GitHub OTA and device wipe.
   - The `.sig` file (max `128 B`) is read into RAM first. SHA-256 is computed by reading written bytes back **from flash** so swapping the SD card cannot bypass verification.
   - A file with a `.sig` that fails verification is **always refused**, even when unsigned apps are allowed. Refusal or cancel after writing began erases the first sector of the inactive slot so a partial image cannot boot.
   - **`Unsigned apps`** (`rlp_sec/sd_unsign`) defaults to **OFF**, can only be changed on the physical LCD (two-tap confirmation to turn ON), and is cleared to **OFF** by **Defaults**. The Web API is read-only for slots, SD installs, and `allowUnsigned`.
   - **Risk:** Unsigned or third-party apps execute with **full access to the board**, including saved Wi-Fi passwords, the GitHub PAT, signing keys, and the TLS private key. With the [secrets vault](#secrets-vault) on, an app finds only encrypted passwords, token and private key. See [APPS_AND_SLOTS.md](APPS_AND_SLOTS.md).

5. **Deleted secrets and damaged settings:**
   - Forgetting a network, or changing the token, the PIN or the hotspot password, sets a mark. The next start overwrites deleted entries of NVS with zeros, also with the vault off.
   - If NVS cannot be opened but holds settings of OverSeer, nothing is erased. The start check fails and the board stays in Recovery without a network until **Erase settings** is tapped twice at the board. This also deletes the lock code, so it is no protection against somebody who holds the board.
6. **Relay (off by default):**
   - The link holds 256 random bits. The name of the room at the relay is made from them with HMAC-SHA256, so the relay cannot go back from the name to the key.
   - Each visit gets two new AES-256 keys, one for each direction, from the secret and 16 random bytes of each side. The board proves that it has the secret before the browser sends anything. Messages are sealed with AES-256-GCM and numbered: a changed, repeated or missing one ends the visit.
   - The requests end at the board's own web server, over a connection inside the chip. PIN, sessions and the count of wrong PINs are the same as at home. The same port from outside the chip still only points to HTTPS.
   - **Not protected:** a relay can cut the connection, count bytes and hand out a changed page (open `relay/page.html` from your disk against that). There is no forward secrecy: with the link, a recording can be read later. The browser cannot tell a relay visitor's address to the board, so all visitors share one count of wrong PINs.

## Secrets vault
Off by default. **Not tested on a board yet**; checked on the PC with the real mbedTLS and, for the cleaning of the settings area, with the NVS code of ESP-IDF.

**What it encrypts:** saved Wi-Fi names and passwords, hotspot name and password, GitHub token, custom web PIN, the private key of the web server, and the secret for private addresses. The web sign-in that normally survives a restart is not stored at all.

**How:**
- A random 256-bit data key encrypts each secret with AES-256-GCM (mbedTLS), with a new random 96-bit nonce for each write. Record name and format version are authenticated, so records cannot be exchanged. Writing the same value again changes nothing.
- The data key is encrypted with a key from the passphrase: PBKDF2-HMAC-SHA256, 16 byte random salt. The number of rounds is measured on the board to take about one second, is never below 20,000, and is stored and authenticated with the record.
- Random numbers come from an AES-CTR-DRBG. It is seeded at the start of every boot with the hardware source switched on (`bootloader_random_enable()`), before Wi-Fi and the ADC are used.
- The same generator makes the web PIN, web sessions, the hotspot password and the key for the Wi-Fi picture of apps, also with the vault off.
- A new passphrase encrypts only the data key again. The board suggests six random words from the EFF short word list (1296 words, 62 bits). An own passphrase needs 16 characters or more, and not only digits.
- Each try is saved before it is checked. After five wrong ones the wait is 60 s and doubles up to an hour, also after a restart.
- Only a touch at the board can turn it on, open it, change it or turn it off. The live screen shows a black picture then.

**While it is locked:** no saved network is joined, and the hotspot and the web server do not start. Reading and writing secrets fails; there is no way back to plaintext and nothing replaces the encrypted records.

**Moving in:** encrypted copies are written, read back and compared, then one mark switches over. The next start deletes the plaintext and overwrites deleted entries of the settings area (NVS) and of the launcher's files with zeros. Every step can be repeated after a power cut. Old copies in unused app space are erased. Copies inside the installed app or its data stay, and the board says how many it found.

**Before an app starts:** the web server and Wi-Fi are stopped, keys and secrets are overwritten with `mbedtls_platform_zeroize()`, and so is all free memory. The same cleaning runs in every `esp_restart()`.

**Locking again:** the vault is locked after every start. **Lock now** at the board or **Lock the vault** on the web page restarts it, and so does **Auto** after 10, 30 or 60 minutes without a touch, a change on the web page or a running job. A restart is used because only it removes the keys from the whole memory.

**Older launchers:** while the vault is on, a launcher whose program does not contain the mark of the vault is refused, as an update and as a restored copy. At the board a restored copy can still be started after a warning.

**Checking a board:** `python scripts/check_board.py --port COM3` reads the flash through the loader in the chip's ROM and compares the launcher and, from 2.5.0 on, the bootloader with the official release. An update does not change the bootloader, so a difference there can be an older genuine one: the script then says `NOT CHECKED`. If somebody else had the board, flash OverSeer with its bootloader again.

**Limits:**
- **While the vault is open, its key is in the memory of the chip.** Someone who holds the running board may be able to restart it into the USB loader without switching it off, and read that memory. This has not been tried. Lock the vault or cut the power before you leave the board alone.
- **A fake launcher can steal the passphrase.** Without Secure Boot, anyone with USB access, and any installed app, can replace OverSeer with a copy that records what you type. After the board was out of your hands, do not enter the passphrase before you have checked it with `scripts/check_board.py` or flashed OverSeer again.
- **A weak passphrase can be guessed offline.** Whoever copied the flash can try passphrases on fast computers, without the waiting time. About one second on this small chip is far less than that on a PC. Only a long random passphrase helps.
- **The key for the Wi-Fi picture of an app** stands readable in that app, because the app needs it while OverSeer does not run. It opens only that picture, the letters of the monitor and, if **Apps: Touch** was on, the touch screen of the app, no password and not OverSeer. With touch, whoever has the address can do in the app what somebody at the board can do. Positions are encrypted like the letters, and a recorded one does nothing.
- **Not encrypted:** apps and their data, files on the SD card that you do not [encrypt](#encrypted-files-on-the-sd-card), all settings that are not secret, trusted public keys, the certificate, and the log. The lengths of most records are fixed, but the names of the records are readable.
- Apps cannot read the secrets, but they can delete or damage the vault, put back an older copy of it, or reset the count of wrong tries.
- A flash copy made **before** the vault was turned on holds the plaintext, and one made before a change opens with the old passphrase. Change the passwords themselves if that matters. That also applies to backups that `migrate_layout.py` saved on a PC.
- An encrypted old value, such as a forgotten network, stays in flash until the next start overwrites it.
- Free memory is cleaned before an app starts, but parts of the stacks of running tasks can keep fragments.
- The self-destruct code is outside the vault as a salted hash (4096 rounds) and can be guessed offline. Never use it as part of the passphrase.
- Overwriting a file on an SD card does not reach every old copy, because cards move data around.
- An older launcher does not know the vault. If you start one anyway, or flash it over USB, it runs without the secrets, and what it saves is plaintext. The next start of a version with the vault removes that plaintext and does not take it over.

### Encrypted files on the SD card
- **What:** files that you encrypt in **Files**, and saved app data while the vault is on. The result is `<name>.enc`. Copies of app data have the first 8 hex digits of the key's identification in the name, which does not help to find the key.
- **How:** a random 128-bit key for files lies in the vault as a record of its own. Each file gets its own 256-bit key from it with HMAC-SHA256 and 16 random bytes. AES-256-GCM encrypts blocks of 4 KB. The number of the block, a mark on the last one and the head of the file are checked, too. Changed, moved, missing or cut-off blocks are found. The format is described in `firmware/core/vault/card_file.h`.
- **Order:** the encrypted file is written, read back and compared before the readable one is overwritten and deleted. **Decrypt** also checks the new file before it deletes the encrypted one. Before it writes, it notes the name and reserves the whole size, so after a power cut the next start can overwrite the readable rest.
- **The code on paper** is the key itself, with 12 bits to find typing errors. Whoever has it opens all these files, without the passphrase. It is shown only on the screen of the board, never in the browser.
- **Turning the vault off deletes the key**, because it is never saved as plaintext. The board shows the code before. Another passphrase does not change the key.
- **Limits:** names, sizes, dates and folders stay readable. The card can keep old copies of a file that was readable once: encrypting does not reach them. Files that apps write are readable until you encrypt them. An encrypted file can be deleted or replaced by an older one of the same key without a warning. Who is signed in to the web page while the vault is open can decrypt files.

### Backup of all settings
- **What:** `/overseer/settings.bak` has the saved entries of the settings, the web server's key, the lock and the vault, in the format of encrypted files. With the vault off, these secrets are plaintext inside the encryption, so the code is as valuable as all of them together. With the vault on, they are also encrypted with the passphrase.
- **Key:** the key for files if the vault is on, otherwise 128 new random bits for each backup. Those are shown once and not saved.
- **Restore** works only at the board. The whole file is checked before anything changes. A mark in the settings shows an interrupted restore; the next start then deletes all of them, so that an old lock and new settings are never mixed.
- **Limits:** who has the board, the card and the code can go back to an older backup, with the code of the lock and the passphrase from then. Who can use the unlocked board can restore a backup of their own; they could as well wipe it.

### Crash report
`/storage/crash.txt` and `/overseer/crash.txt` hold the reason, the task, the version and addresses in the program, no contents of the memory. They are not encrypted.

**Effects on other functions:**
- **Saved app data:** with a locked vault, an app with saved settings cannot be replaced while **Keep app data** is on, and an app whose data is encrypted on the card cannot be installed. Open the vault first.
- **Autostart** counts down on the passphrase screen and starts the app without the passphrase. A touch stops it. With an armed dead man's switch it waits for the clock, so with a locked vault the app does not start by itself.
- **Remote lock, unlock, check-in and erase** need the web page, so they work only after the passphrase.
- **Updates:** a finished update is confirmed before the passphrase is asked, so it is not rolled back. Checking and downloading need Wi-Fi, so the vault must be open.
- **Dead man's switch:** the right passphrase counts as a check-in, unless the board is locked. If the time runs out while the vault is locked and the clock is not set, the board locks and erases nothing. If the clock is set, it erases as before.
