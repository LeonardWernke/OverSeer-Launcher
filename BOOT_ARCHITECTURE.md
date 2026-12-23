# OverSeer — Boot & Recovery Architecture

## Boot Sequence

```text
POWER ON
   |
   v
ESP32 ROM Bootloader (silicon, 0x0000)
   |
   v
ESP-IDF Second-Stage Bootloader (0x1000, CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y)
   |-- power-on or RESET while an app is selected -> selects the launcher again
   |--    (RESET setting "Stay in app", mark at 0xD000: only if BOOT is held within 2 s, green light)
   |-- reads otadata (0xE000) -> selects ota_0 or ota_1
   |-- if image is PENDING_VERIFY and previously reset unconfirmed -> AUTO ROLLBACK to working slot!
   v
app_main() [firmware/main/main.c]
   |-- 1. Logging Manager (RAM ring buffer + ESP_LOGx)
   |-- 1b. Flash boost (own code at QIO 80 MHz after a read check; skipped after a crash; every restart returns to DIO 40 MHz)
   |-- 2. Hardware Manager (ESP32-D0WD-V3 info, flash size, GPIO reservation, RGB, LDR, BOOT pin)
   |-- 3. Storage Manager (NVS + SPIFFS /storage + optional microSD /sdcard)
   |-- 4. Structured Boot State (rlp_sys/bstate) & OTA Txn Recovery (rlp_txn/txn)
   |-- 5. Partition & Firmware Validation (required partitions, esp_image_verify, HW ID, bootloader compat)
   |-- 6. Configuration Manager (v4 CRC32; fallback cfg_bin -> cfg_prev -> /storage/config_backup.bin -> defaults)
   |-- 7. Display (ILI9341 HSPI + LEDC BL + ID4 probe) + Touch (XPT2046) + LVGL Boot Screen
   |-- 8. Diagnostics Manager & Offline Boot Health Gate (flash, partitions, app img, HW compat, NVS, heap >=32 KB)
   |--    (NEVER requires Wi-Fi, GitHub, SNTP, SD, or touch — auto-rolls back PENDING_VERIFY on critical fail!)
   |-- 9. Module Registry (14 Phase 2-7 placeholders + Settings Core) + per-boot Web Admin PIN
   |
   +--> If BOOT held OR crash_fails >= 3 OR critical health gate failed:
   |        --> OFFLINE RECOVERY MODE (diag snapshot, logs, Restore, Rollback, Reboot; Wi-Fi OFF)
   |
   +--> Else if safe_mode_requested OR crash_fails == 2:
   |        --> SAFE MODE (core diagnostics, config repair, Rollback, Reboot; Wi-Fi/Web/AutoCheck OFF)
   |
   +--> Else:
            --> Start Wi-Fi (exp backoff) & GitHub auto-checker (non-forcing)
            --> Mark OTA valid + commit ota_txn + reset crash_fails=0 + save diag_last.txt
            --> On home layout, if running healthy in ota_1: move home (copy ota_1 -> ota_0, SHA-256 check both, verify, set boot to ota_0, restart; max 3 attempts)
            --> Eye boot animation (rlp_ui_boot_finish; BOOT or touch skips)
            --> 4-corner touch calibration ONLY if no usable calibration saved in NVS (hold BOOT 3 s in RUNNING to recalibrate)
            --> OverSeer DASHBOARD (Web UI starts once RUNNING)
            --> Low-priority SD launcher auto-backup task (if running valid in ota_0 and SD mounted)
```

## 4 MB Flash Partition Table (`partitions/partitions_launcher_4mb.csv`)

| Partition | Type / SubType | Offset | Size | Purpose |
| :--- | :--- | :---: | :---: | :--- |
| `nvs` | data / nvs | `0x009000` | 16 KB | Settings, boot failures, SD backup records (`rlp_bkp`) |
| `phy_init` | data / phy | `0x00D000` | 4 KB | RF PHY calibration data |
| `otadata` | data / ota | `0x00E000` | 8 KB | Active OTA slot selector |
| `ota_0` | app / ota_0 | `0x010000` | **1344 KB** | Home slot (launcher only) |
| `ota_1` | app / ota_1 | `0x170000` | **2624 KB** | App & staging slot (trial updates + large apps) |
| `seerfs` | data / spiffs | `0x160000` | 64 KB | Config backup (`/storage/config_backup.bin`) + boot log |

### Why Home Layout (`ota_0` 1344 KB + `ota_1` 2624 KB)?
Moving the backup launcher to the SD card (`/launcher`, verified against its NVS SHA-256 record) frees flash so third-party apps get **2624 KB** while preserving **offline, automatic rollback** during launcher trial runs in `ota_1`. Existing boards need a one-time USB migration with `scripts/migrate_layout.py`. The firmware still supports the legacy equal-size table (`partitions/partitions_dual_ota_4mb.csv`) at run time.
