# ROADMAP.md — OverSeer

- **v1.0.0-p1 (Complete, tag `backup-phase1-8f68987`):** ESP-IDF 5.5.3 dual-OTA foundation, core managers, display/touch/SD drivers, boot screen & dashboard.
- **v2.0.0 (Current, schema `v4`, hardened):**
  - Dual-OTA bootloader with automatic rollback, **offline boot health gate**, **structured boot-state & crash-reset filter**, **Safe Mode** & **Offline Recovery** (live `COM3` verified).
  - **ECDSA P-256 key lifecycle** (fingerprints, NVS revocation, optional root-key rotation hook, two-step LCD-approved provisioning) + **persistent CRC32 `ota_txn` transaction manager**.
  - **PIN-protected Web UI** (128-bit session + CSRF, 5-fail/60s `429` lockout, `GET /api/diag`, `Safe Mode`, Discrete Mode w/ `BOOT` wake, honest plain-HTTP banner).
  - **Atomic config (`cfg_prev` + `.tmp`/`rename()`), protected SPIFFS files, temp cleanup, `<48 KB` warning**, exponential Wi-Fi backoff, HTTPS retry & captive-portal HTML rejection.
  - XPT2046 57-byte burst + mandatory 4-corner calibration, Zero-HScroll UI, Custom Theme Maker, Big / Accessible Mode, linked backlight `%` + save-on-release.
- **Next (v2.1 — Pre-Release Validation):**
  - Tap **`Reboot`** on `COM3` to exit Recovery Mode and complete live smoke tests of PIN-protected Web UI (`401`/`429`/`200`, `GET /api/diag`, `POST /api/pubkey` staging + LCD reject/approve).
  - Complete remaining interactive screen checklist in `TESTING_REPORT.md` (LCD Bars, Touch Test, Big Mode, Theme Maker, Discrete Mode, OTA/cancel/rollback).
  - Provision owner's `release_pub.pem` + set up dedicated `OverSeer` GitHub repo & CI release pipeline using `scripts/generate_manifest.py` + `scripts/sign_release.py`.
  - Install host `gcc` (or CI workflow) to execute `tests/test_core_logic.c`.
  - Trim flash slightly or monitor `ota_0` headroom (`75.2%`, `444 KB` free) before adding modules.
- **Future Phases (3+):** Authorized diagnostic expansion modules (`IR`, `NFC/RFID`, `CC1101`, `nRF24`, `GPS`, `W5500`, `ESP32-S3` USB bridge, `RTL-SDR` companion, `AI Lab`).
