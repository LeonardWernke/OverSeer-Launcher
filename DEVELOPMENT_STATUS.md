# DEVELOPMENT_STATUS.md — OverSeer Foundation v1.0 (`v2.0.0`, schema `v4`)

Classifications per §13: `IMPLEMENTED`, `COMPILED`, `SOFTWARE TESTED`, `HARDWARE TESTED`, `SIMULATED`, `AWAITING INTERACTIVE CONFIRMATION`, `BLOCKED`, `DEFERRED`.

| Subsystem / Feature | Status | Evidence / Notes |
| :--- | :---: | :--- |
| ESP-IDF 5.5.3 dual-OTA bootloader & rollback | `HARDWARE TESTED` | Boots `ota_0`, `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`; `ota_txn_logic` aligned with `PENDING_VERIFY`/`HEALTH_CHECK` |
| Structured Boot Health Gate (offline-only) | `HARDWARE TESTED` | Live `COM3`: `Health=HEALTHY Gate=PASS Heap=161K OTA=71%` (`1,315,664 B`, `507 KB` free, budget `<=78%`) |
| Persistent Boot State & Crash-Reset Filter (`rlp_sys/bstate`) | `HARDWARE TESTED` | Verified `Boot #32 fails=0`; live escalation `2 -> SAFE_MODE`, `>=3 -> RECOVERY` |
| Safe Mode & Offline Recovery Mode | `HARDWARE TESTED` | Fixed `NULL s_lock` panic in `rlp_net_get_status()`; verified stable idle `RECOVERY` on `COM3` |
| Hardware Manager (`rev3.1 @240MHz`, 4 MB, GPIO table) | `HARDWARE TESTED` | Verified live on `COM3` (`ESP32-D0WD-V3 rev3.1`) |
| Storage Manager + SD Expansion HAL (`NVS`, `SPIFFS`, optional `SD`) | `HARDWARE TESTED` (NVS/SPIFFS) / `COMPILED` (SD HAL) | `SPIFFS OK (16/345 KB, 329 KB free)`; `release_pub.bak`/`pending_pub.tmp` protected; `esp_vfs_fat_info()` free MB + `/sdcard/{firmware,backups,libs,apps,reports,recovery}` ready |
| Logging Manager (mutex-guarded RAM ring + `/storage/boot.log`) | `HARDWARE TESTED` | Thread-safe FreeRTOS mutex + rotation; Admin PIN never written to persistent logs |
| Diagnostics Manager + Report Export (`diag_last.txt`, `/api/diag`) | `HARDWARE TESTED` | Live `GET /api/diag` (`200`, `709 B`, zero PIN leak) + heap-buffered snapshot |
| Config Manager (`v4` CRC32 + `cfg_prev` + atomic backup + repo guard) | `HARDWARE TESTED` | `rlp_cfg_load()` runs `rlp_cfg_sanitize()`; defaults empty, `autoCheck=0`, `RLPhantom24` blocked |
| Isolated PAT storage (`rlp_sec` NVS) | `COMPILED` | Write-only, omitted from backups/logs/API |
| Display (`ILI9341`) + Touch (`XPT2046`, mandatory 4-pt cal) | `HARDWARE TESTED` (init/cal) / `AWAITING INTERACTIVE CONFIRMATION` (bars/touch dot/discrete) | `ID4=0x000000`; `Cal OK` verified; LVGL trimmed (-66 KB) |
| Network Manager (`esp_wifi` STA, backoff, NULL-safe getters) | `HARDWARE TESTED` | Joins the saved network by itself; backoff `2s->4s->8s->16s` |
| GitHub Manager (HTTPS, `MAX_CERTS=200`, retry, HTML/repo guards) | `HARDWARE TESTED` (TLS) / `COMPILED` (retry/HTML/blocklist) | Live TLS verified earlier (`rl=46`); `RLPhantom24` blocked; drives full 13-state `ota_txn` |
| ECDSA P-256 Key Lifecycle (`secp256r1`, `.tmp`, `.bak`, duplicate, revoke) | `HARDWARE TESTED` (stage + LCD reject) / `COMPILED` (P-256/dup/bak) | Release key of this project staged and approved on hardware on 2026-12-22 (see [KEY_PROVISIONING.md](KEY_PROVISIONING.md)) |
| Transactional OTA (`ota_txn_logic.h/.c` + `ota_txn.h/.c`) | `SOFTWARE TESTED` (invariants/CI) / `COMPILED` (device) | 13 states (`IDLE..COMMITTED`/`ABORTED`/`ROLLED_BACK`), CRC32, transition validator, power-loss recovery |
| Signed Release Pipeline (`sign_release.py`, `generate_manifest.py`, `release.py`) | `SOFTWARE TESTED` | Produced verified signed `release/` bundle (`firmware.bin`, `.sig`, `manifest.json`, `release_pub.pem`, `SHA256SUMS`, `RELEASE_NOTES.md`) with zero private-key leakage |
| GitHub Actions CI (`.github/workflows/ci.yml`) | `IMPLEMENTED` | Runs `host_tests.py`, `gcc -std=gnu11 -Wall -Wextra -Werror tests/test_core_logic.c`, PlatformIO build, budget check, unsigned CI artifact (no privkey in CI) |
| Embedded Web UI (PIN, token+CSRF, `429`, `/api/diag`, `/api/pubkey`) | `HARDWARE TESTED` (`10/10` live checks) / `COMPILED` (configurable PIN) | Custom 6-digit PIN in isolated `rlp_sec/web_pin` (`SETTINGS -> Set PIN` or Web UI); clears back to random per-boot; invalidates active sessions on change |
| Foundation OS Module Registry (`module_manager.h/.c`) | `COMPILED` | 9-state lifecycle (`DISCOVERED..OFFLINE`), GPIO/deps/flash/RAM/permission/profile declarations; native plugins disabled |
| Host Python suite (`scripts/host_tests.py`) | `SOFTWARE TESTED` | **PASS** (11 hardening invariants + manifest/ECDSA/wrong-key rejection + budget `<=78%` + secret scan) |
| Core C unit tests (`tests/test_core_logic.c`) | `IMPLEMENTED` (CI unblocked; local `winget` blocked) | Local `winget` user-scope install blocked in elevated shell; unblocked via GitHub Actions `gcc` CI |
| Secure Boot v2 / Flash Encryption | `DEFERRED` | Intentionally deferred (irreversible eFuses) |
