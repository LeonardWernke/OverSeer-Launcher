# Hardware reliability drills (OverSeer)

Operator guide for [scripts/ota_drill.py](../scripts/ota_drill.py) on the 4 MB dual-OTA ESP32 target (`partitions/partitions_dual_ota_4mb.csv`).

## Prerequisites

- Python 3.12+
- `pyserial` (`pip install pyserial`)
- `esptool.py` v4.11 (pass its path with `--esptool`; never run `erase_flash`)
- USB-UART connection to the board (close any open serial monitor first)
- Device Wi-Fi connected on the same LAN for `interrupt` and `refuse-unsigned`
- `WebAdminPIN` from the physical LCD (**Settings > Connection > Web access**; no longer printed on UART0):
  - Set `RLP_PIN` in your shell environment, or let the script prompt via `getpass`.
  - Never pass the PIN as a command-line argument.
- TLS certificate pinning for `interrupt` and `refuse-unsigned`: pass `--cert-fp <SHA-256-or-8-byte-LCD-prefix>` (colons optional) from the **Settings > Connection > Web access** screen. Without `--cert-fp`, the script prints a warning and accepts the self-signed cert without verifying device identity.
- Touch calibration: boot runs 4-point touch calibration only when no usable calibration is saved in NVS. If prompted, **tap the four targets on the LCD** when the script needs the Web UI. (Hold `BOOT` for 3 s while running to recalibrate. Do not hold `BOOT` at startup; that enters Recovery Mode.)
- Drill images for `rollback`: must contain `RLP_DRILL_BUILD` and fit in one OTA slot (`0x1C0000` bytes).
- For `interrupt`: a signed pending update must already be detected on the device (`gh.updAvail == true`).
- For `refuse-unsigned`: the device must have **no trusted public key** (`hasPubkey == false`) and a pending update (`gh.updAvail == true`).

## Safety guarantees

- Serial opens with DTR and RTS low so opening does not hold the chip in reset.
- All `WebAdminPIN` digits are redacted from console output and saved logs.
- Every wait and subprocess call has a timeout.
- Never erases the whole flash.
- Never writes bootloader (`0x000000..0x007FFF`), partition table (`0x008000`), `nvs` (`0x009000`), `phy_init` (`0x00D000`), or `seerfs` (`0x160000`).
- Prints every flash offset and length before writing. Add `--dry-run` to preview any command without touching hardware.
- Exit code `0` means `PASS`; any other exit code means `FAIL`.

## Commands

Replace `<ESPTOOL>`, `<PORT>`, `<IP>`, and file paths with your environment values.

### 0. Offline self-test (no hardware)

```powershell
python scripts/ota_drill.py --self-test
```

### 1. Full 4 MB backup

Refuses to overwrite an existing file. Save the printed SHA-256.

```powershell
python scripts/ota_drill.py backup --esptool <ESPTOOL> --port <PORT> --out backup_4mb.bin
```

Expected result:
- `Backup size: 4194304 bytes`
- `SHA-256: <64 hex chars>`
- `PASS: 4 MB flash backup complete`

### 2. Rollback drill — health gate failure

```powershell
python scripts/ota_drill.py rollback --esptool <ESPTOOL> --port <PORT> --backup backup_4mb.bin --image drill_gate.bin --expect gate --yes-overwrite-inactive-slot --log-out drill_gate.log
```

Expected result:
- Drill image writes only to the inactive slot (`ota_0` at `0x010000` or `ota_1` at `0x1D0000`).
- New `esp_ota_select_entry_t` (`ESP_OTA_IMG_NEW`, `seq` strictly higher than current) writes only to the `otadata` sector that does **not** hold the current valid entry (`0x00E000` or `0x00F000`).
- Serial shows `RLP_DRILL_BUILD`, `PENDING_VERIFY health gate FAILED` (or `Triggering ESP-IDF automatic rollback`), then original slot with `Health=HEALTHY Gate=PASS`.
- `PASS: rollback drill succeeded`

### 3. Rollback drill — crash / panic / WDT

```powershell
python scripts/ota_drill.py rollback --esptool <ESPTOOL> --port <PORT> --backup backup_4mb.bin --image drill_crash.bin --expect crash --yes-overwrite-inactive-slot --log-out drill_crash.log
```

Expected result:
- Same safe write targets as above.
- Serial shows `RLP_DRILL_BUILD`, a crash/panic/WDT marker (`Guru Meditation Error`, `abort() was called`, `assert failed`, `Task watchdog got triggered`, `Interrupt wdt timeout`, or `Backtrace:`), then original slot with `Health=HEALTHY Gate=PASS`.
- `PASS: rollback drill succeeded`

### 4. Restore inactive slot from backup

Refuses to overwrite the active slot.

```powershell
python scripts/ota_drill.py restore-slot --esptool <ESPTOOL> --port <PORT> --backup backup_4mb.bin --slot <0|1>
```

Expected result:
- Writes `0x1C0000` bytes from the backup to the inactive slot offset only.
- `PASS: restored ota_<0|1> from backup_4mb.bin`

### 5. Interrupt drill — reset mid-download

Tap the four touch calibration targets if prompted (skipped automatically when valid calibration is saved) so the Web UI is reachable first. Set `RLP_PIN` or enter it when prompted.

```powershell
python scripts/ota_drill.py interrupt --ip <IP> --cert-fp <CERT_FP> --percent 30 --port <PORT> --log-out drill_interrupt.log
```

Expected result:
- Logs in, verifies `gh.updAvail == true`, calls `update_now`, reads `Download N%` lines from serial until `N >= 30` (the Web UI pauses during a download), pulses RTS to reset.
- Serial shows `Recovered OTA txn: ... -> ABORTED`, then original slot with `Health=HEALTHY Gate=PASS`.
- `PASS: interrupt drill succeeded`

### 6. Refuse-unsigned drill — no trusted key

Tap the four touch calibration targets if prompted so the Web UI is reachable first.

```powershell
python scripts/ota_drill.py refuse-unsigned --ip <IP> --cert-fp <CERT_FP>
```

Expected result:
- Confirms `hasPubkey == false`, calls `update_now`, polls `/api/status`.
- Reports `No trusted key`, active slot unchanged, `downloading=false`, `dlPct` stayed `0%`.
- `PASS: refuse-unsigned drill succeeded`

## Recovery steps

- **Drill image left in inactive slot:** Run `restore-slot` with the inactive slot index (`0` or `1`) and your verified `backup_4mb.bin`.
- **Device in Recovery Mode or Safe Mode:** Use the on-screen rollback option, or reflash the inactive slot / inspect serial logs to confirm which slot is active before restoring.
- **Full recovery needed (last resort):** Verify the SHA-256 of `backup_4mb.bin`, then restore only the required regions with `esptool.py` (avoid `erase_flash`). Only rewrite `nvs`, `storage`, or the full image intentionally with the operator present, since that overwrites device config and keys.
- **Web UI unreachable after reset:** Confirm you tapped all four touch calibration targets on the LCD. Check UART0 for the assigned IP address.
- **Session locked (`401` or `429`):** Confirm `WebAdminPIN` on the LCD. Five wrong attempts trigger a 60-second lockout.

## Results table

| Drill | Date | Operator | Firmware / Slot | Backup SHA-256 (prefix) | Status | Notes |
| --- | --- | --- | --- | --- | --- | --- |
| Offline `--self-test` | 2026-12-22 | Claude Code | — | — | PASS | |
| `backup` (4 MB) | — | — | — | — | NOT RUN | |
| `rollback --expect gate` | 2026-12-22 | Claude Code | 2.0.0 / ota_0 | 98eda336006aa41c | PASS | Forced gate failure in ota_1, back on ota_0 HEALTHY, fails=1 |
| `rollback --expect crash` | 2026-12-22 | Claude Code | 2.0.0 / ota_0 | 98eda336006aa41c | PASS | abort() in ota_1, transaction recovered to ROLLED_BACK, ota_0 HEALTHY |
| `restore-slot` (inactive) | 2026-12-22 | Claude Code | ota_1 | 98eda336006aa41c | PASS | Previous slot image restored, write hash verified |
| `interrupt` (RTS reset mid-OTA) | 2026-12-22 | Device owner + Claude Code | 2.0.0 / ota_0 | — | PASS | Reset 5 s into the v2.0.1-test2 download; transaction recovered to ABORTED, booted ota_0 HEALTHY. Run with a serial script, not `ota_drill.py` |
| `sd-install` | 2026-12-22 | Claude Code | 2.0.0 / ota_0 | ota_1 | PASS | Run by a temporary test build on a real SD card. Signed release installed; one changed bit, bad signature, unsigned while OFF and cancel all refused with the slot erased or untouched |
| `sd-power-loss` | 2026-12-22 | Claude Code | 2.0.0 / ota_0 | ota_1 | PASS | Restart after the last write, before the signature check: slot erased at the next start |
| `app-return` | 2026-12-22 | Claude Code | 2.0.0 / ota_0 | ota_1 | PASS | Breakout 2.1.0-game started from ota_1; reset returned to the launcher, failure count 0 |
| `bootloader-return` | 2026-12-22 | Claude Code | 2.0.0 | both | PASS | Arduino test app that marks itself valid. Bootloader 1: reset stayed in the app. Bootloader 2: reset returned to the launcher from ota_0 and ota_1; software restart and deep sleep stayed in the app; launcher in both slots: selection unchanged |
| `run-full-flash` | 2026-12-22 | Claude Code | 2.0.0 | both | PASS | Temporary test build: full-flash Arduino image on a real SD card, app extracted, installed, started; after reset it was listed as installed and started again without copying |
| `refuse-unsigned` (no trusted key) | 2026-12-22 | Device owner | 2.0.0 / ota_0 | — | PASS | Manual run: Update Now on v2.0.1-test1 refused with "No trusted key" (reported by the operator) |
| Key staging and LCD approval | 2026-12-22 | Device owner | 2.0.0 / ota_0 | — | PASS | Key of this project; lowest free stack 2124 B (httpd), 3452 B (main) |
| Dropped connection and resume | 2026-12-22 | Claude Code | temporary download-only build | — | PASS | 3 of 3 downloads with 2 forced drops each; signatures verified, not installed |
| Full signed OTA install | 2026-12-22 | Device owner | 2.0.0 / ota_0 to 2.0.1-test2 / ota_1 | — | PASS | Signature VERIFIED, PENDING_VERIFY boot HEALTHY, transaction COMMITTED |

Notes: the `rollback` drill installs over serial, not through an OTA download, so the firmware logs one expected `Unexpected txn transition` warning. The release signing key (of this project) is approved on hardware and the full signed OTA drill passed on `2026-12-22`.
