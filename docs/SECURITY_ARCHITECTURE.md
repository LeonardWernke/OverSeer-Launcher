# Security architecture

## Implemented controls
- **Outbound TLS Verification (OTA/GitHub):** `esp_http_client` enforces `https://` with ESP-IDF's Mozilla common CA bundle (`CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_CMN=y`, `MAX_CERTS=200`, dynamic buffers) after SNTP clock sync. No `setInsecure()` bypasses exist. JSON fetches reject `Content-Type: text/html` captive portals.
- **Inbound HTTPS Web UI (`web_tls.c`, `web_tls_logic.c`, `web_server.c`):**
  - Per-device ECDSA P-256 key and self-signed X.509 v3 certificate (SHA-256, 16-byte random positive serial, `CN=OverSeer`, SAN DNS `rl-phantom.local`, `CA:FALSE`, `digitalSignature`, `serverAuth`, valid `2026-01-01` to `2045-12-31`).
  - Stored as DER in NVS namespace `rlp_tls` with a commit marker (`commit` cleared before writing `cert`/`key`/`cert_sha`, set after `nvs_commit`) so power loss mid-write forces regeneration. Loaded and validated (parse + `mbedtls_pk_check_pair`) on an 8 KB one-shot worker task; temporary key buffers are zeroized with `mbedtls_platform_zeroize`.
  - Served with `esp_https_server` on port `443` (10 KB stack, 3 sockets, LRU purge, session tickets off). Never falls back to plain HTTP. Pauses during firmware downloads because both together leave under 6 KB of heap.
  - Port `80` runs a separate minimal redirect server (3 KB stack, 2 sockets, single wildcard `GET` handler) answering `301` to `https://<device-ip>/` from `rlp_net_get_status()`, never from the `Host` header.
  - SHA-256 certificate fingerprint (first 8 bytes, `AB:CD:...`) is shown on the LCD **Web access** screen. Verification is manual; browsers warn because the certificate is self-signed.
- **Web UI Auth & Headers:**
  - Admin PIN (6 random digits per boot, or 6 to 12 of your own in `rlp_sec/web_pin`), shown only on physical LCD (**Settings > Connection > Web access**). Never printed on serial/UART0, logged, or returned by any API.
  - `POST /api/auth` issues 128-bit random `token` + `csrf` (`1800 s` TTL, max 2 sessions, constant-time compare). Sensitive GETs require `X-RLP-Token`; all state-changing POSTs require `X-RLP-Token` + `X-RLP-CSRF`.
  - The fifth wrong PIN in a row triggers a 60 s `HTTP 429` lockout, which doubles with each further one up to an hour (count kept in NVS, so a restart does not end it).
  - Page responses send `Cache-Control: no-store`, `X-Content-Type-Options: nosniff`, `X-Frame-Options: DENY`, and `Referrer-Policy: no-referrer`.
- **Manifest & Integrity Verification:** `manifest_logic.c` validates `manifest.json` (`target_board`, `hw_rev`, `min_bootloader_major`, `min_fw_version`, `channel`, `downgrade`, `binary_size <= alt_slot`, safe filenames, 64-hex `sha256`) before flashing, verifies streaming SHA-256, checks the signed image version matches the manifest version, and tracks full lifecycle state in NVS (`ota_txn`).
- **ECDSA P-256 Key Lifecycle & Protected Provisioning:**
  - `crypto_verify.c` validates P-256 curve strictly, computes SHA-256 fingerprints of canonical PEM bytes (`pem_text.h`), tracks `key_version`, and checks NVS `rlp_keys/revoked` (max 4; no UI/API populates this list yet).
  - Two-step provisioning: `POST /api/pubkey` stages `/storage/pending_pub.pem` atomically and never overwrites `/storage/release_pub.pem`. Physical approval via **Settings > System > Launcher update** is required.
  - See [KEY_PROVISIONING.md](KEY_PROVISIONING.md) for owner instructions and current limits.
- **Stored Credentials & Physical Wipe:**
  - GitHub PAT and custom Web PIN live in isolated NVS namespace `rlp_sec` (write-only, omitted from backups/logs/API).
  - `network_manager.c` calls `esp_wifi_set_storage(WIFI_STORAGE_RAM)` right after `esp_wifi_init()` and erases any legacy `nvs.net80211` namespace before `esp_wifi_init()`.
  - `rlp_sys_wipe_device()` (`system_manager.c`) is reachable **only** from the physical LCD (**Settings > Security > Wipe device**, two-tap confirmation). Refuses while downloading, stops Web UI and Wi-Fi, shows `Wiping...`, erases and verifies `nvs`, `seerfs` and the app space in 64 KB chunks while feeding TWDT, preserves `otadata`/app slots/`phy_init`/SD card, and restarts.
  - `rlp_sys_self_destruct()` does the same plus `/overseer`, `/firmware` and `/launcher` on the SD card. It is called only by the UI task after `rlp_destruct_poll()`, see [SECURITY_MODEL.md](SECURITY_MODEL.md).
- **Input Validation & File Protection:** Protected storage files cannot be deleted via file manager calls. Repo slugs validated to `[A-Za-z0-9._-]`, channel enum checked (`stable|beta|dev`), POST bodies size-capped, path traversal blocked, no automatic firmware installation.

## ESP32 Secure Boot v2 & flash encryption evaluation
- **NOT enabled.** On `ESP32-D0WD-V3`, Secure Boot v2 and Flash Encryption burn irreversible **eFuses**. Flash contents remain readable with physical access. See [KEY_PROVISIONING.md](KEY_PROVISIONING.md#secure-boot-and-flash-encryption).
