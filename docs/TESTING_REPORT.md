# TESTING_REPORT.md — RL Phantom 2.4 Foundation v1.0 (`v2.0.0`, schema `v4`)

## 1. Build & Automated Host Suite (`scripts/host_tests.py`) — PASS
- `firmware.bin`: **`1,315,664 B`** (**71.7%** of `ota_0`, **`507 KB` free**, hard budget `<=78%`, warn `>=72%`).
- `bootloader.bin`: `26,240 B`.
- `dist\RL-Phantom-2.4-Merged.bin`: `1,381,200 B` (`0x151350`).
- `RAM`: **`136,156 / 327,680 B`** (**41.6%**).
- `partitions`: 64 KB aligned `ota_0`/`ota_1` (`1.75 MB` each), total `4 MB` exact.
- `sdkconfig`: verified rollback, 4 MB flash, 240 MHz, `sys_evt=4096`, `main=6144`, `MAX_CERTS=200`, dynamic TLS buffer, dual SNTP, flash core dump, trimmed LVGL (`CHART=n`, `CALENDAR=n`).
- `manifest + ECDSA`: valid passes; 1-bit corrupt binary fails SHA-256 & ECDSA; tampered signature fails ECDSA; wrong public key fails ECDSA.
- `hardening invariants` (11/11): `ota_txn_logic` 13 states, P-256 curve check + `release_pub.bak` + `pending_pub.tmp`, Web UI never touches `release_pub.pem` + `X-RLP-Token`/`X-RLP-CSRF`/`429`, `RLP_SIG_REVOKED_KEY` + captive-portal HTML guard, protected storage + SD layout HAL, 9-state module lifecycle, crash-reset filter + Safe Mode, `NULL s_lock` guard, repo isolation (`""`/`""`, `autoCheck=0`, `RLPhantom24` block), `.gitignore` key/release rules, zero C trigraphs.
- `secret scan`: **PASS** (zero hardcoded tokens or private keys under `firmware/`).

## 2. Signed Release Bundle Verification (`scripts/release.py`) — PASS
- Offline keypair generated outside the repository (`key of this project`, **not in repo or ESP32**).
- `release/firmware.bin`: `1,315,664 B`, `sha256=a3c45666baad29a4a5630b2f8d715f8737a1489332cebd01e582f0c2dcb7b2e6`.
- `release/firmware.bin.sig`: `72 B` (DER ECDSA P-256, self-verified).
- `release/manifest.json`: `471 B` (`alg=ECDSA-P256-SHA256`, `key of this project`).
- `release/release_pub.pem`: `178 B`; `release/SHA256SUMS`: `412 B`; `release/RELEASE_NOTES.md`: `373 B`.
- Leak guard: confirmed actual private-key base64 material absent from every file in `release/`, including `firmware.bin`. (Note: fixed initial false positive where `mbedTLS` PEM parser literal `"PRIVATE KEY"` exists in `firmware.bin`.)

## 3. Live Silicon Evidence (`COM3`, `ESP32-D0WD-V3 rev3.1`)
- **Latest Foundation v1.0 RC (`1,315,664 B`, `ebb163133`):** `Hash of data verified.`, `Boot #32 slot=ota_0(71%) fails=0`, `SPIFFS OK (16/345 KB, 329 KB free)`, `Loaded v4 config (big=0 web=1 auto=0 repo=RLPhantom24)`, `Health=HEALTHY Gate=PASS Heap=161K Min=161K OTA=71% LCD=1 Touch=1`, Wi-Fi joined (waiting at mandatory 4-corner calibration).
- **Previously verified live on `COM3`:**
  - `test_web_security.py`: **10/10 PASS** (`GET /`, `/api/status`, `401` unauth on 5 routes, valid PIN `200`, `/api/logs` + `/api/diag`, `401` CSRF reject, `400` protected delete, pubkey staging, logout `200 -> 401`, `429` rate limit `[401,401,401,401,429,429]`).
  - Physical LCD **`Reject Key`** cleared `keyPending=false`, leaving active key empty.
  - Safe Mode / Recovery `NULL s_lock` panic caught via `addr2line`, fixed, and verified stable idle `RECOVERY`.
  - GitHub HTTPS TLS verified (`MAX_CERTS=200`, `rl=46`).

## 4. Core C Unit Tests (`tests/test_core_logic.c`)
- **Local status:** `BLOCKED` (no host `gcc`/`clang`/`cl`; `winget` user-scope `zig.zig` install refused in elevated shell context).
- **CI status:** Added `.github/workflows/ci.yml` compiling and executing `tests/test_core_logic.c` via `gcc -std=gnu11 -Wall -Wextra -Werror` on `ubuntu-latest` (runs automatically on push to `main`).

## 5. Remaining Hardware / Release Acceptance Tests
1. **Authenticated Web UI over HTTPS:** The release key was approved on hardware on 2026-12-22. Re-run `test_web_security.py` against the HTTPS server (malformed JSON, oversized body, path traversal, and `RLPhantom24` `autoCheck` block checks). `Wipe Device` has not been run on hardware.
2. **Published Signed GitHub Release + Live OTA Drill:** Publish `release/` to `RL-Phantom-2.4` (`v2.0.0`), point **REPOSITORY** to it, test valid signed OTA, invalid-signature rejection, revoked-key rejection, interrupted download recovery, and rollback.
3. **Interactive Display/UI Eye Checks:** `LCD Bars`, `Touch Test`, `BIG`/`STD` toggle, Theme Maker, Discrete Mode (`BOOT` wake), `SYSTEM -> Export`.
4. **Wall-clock `1800 s` session TTL expiry:** Code-verified + immediate logout tested live.
