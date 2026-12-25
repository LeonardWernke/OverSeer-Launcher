# FIRMWARE_UPDATE_SYSTEM.md

## Autonomous Check vs User-Approved Install
- A background FreeRTOS task (`gh_auto`) periodically checks the configured GitHub repository when Wi-Fi is connected and `auto_check_updates == 1` (default: 60 min).
- **It NEVER downloads or installs firmware automatically.**
- When a newer compatible release (matching `stable` / `beta` / `dev` channel and not matching `declined_version`) is found, the UI shows the 4-option prompt:
  1. **UPDATE NOW** — streams HTTPS `.bin` straight into inactive `ota_x`, verifies SHA-256 + image header + optional ECDSA P-256 signature, sets boot slot, reboots into `PENDING_VERIFY`.
  2. **REMIND ME LATER** — dismisses prompt; stays reachable in **FIRMWARE → Review Upd**.
  3. **DECLINE UPDATE** — saves `declined_version` in NVS; suppresses repeated pop-ups for that release.
  4. **VIEW RELEASE NOTES** — displays release `body` text from GitHub API.

## Safeguards
- Download cancellation (`Cancel` button) aborts via `esp_ota_abort()` without harming the active slot.
- Bootloader (`0x1000`) is **never** modified by routine OTA updates.
- History is recorded in `/storage/update_hist.log`.
- GitHub `X-RateLimit-Remaining` and `X-RateLimit-Reset` headers are tracked and surfaced.
