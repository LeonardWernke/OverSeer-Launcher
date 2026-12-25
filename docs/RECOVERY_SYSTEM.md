# RECOVERY_SYSTEM.md

1. **ESP-IDF Automatic Rollback:** `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`. Any new OTA image boots as `ESP_OTA_IMG_PENDING_VERIFY`; `rlp_update_mark_healthy()` runs ONLY after the offline boot health gate passes (`flash`, `partitions`, `app image`, `HW compat`, `NVS`, `heap >= 32 KB`). Network, GitHub, SNTP, SD, or touch issues **never** trigger rollback.
2. **Crash-Loop Filter & Escalation (`rlp_sys/bstate`):** Only `PANIC`, `INT_WDT`, `TASK_WDT`, and `WDT` resets increment `consecutive_fails`; normal `POWERON`, `SW`, and `BROWNOUT` restarts do not.
   - `consecutive_fails == 2` (or user request via Web UI **`Safe Mode`** / Recovery screen **`SafeMode`**): enters **`SAFE_MODE`** (Wi-Fi, GitHub auto-checker, and Web UI disabled; core diagnostics, config repair, rollback, and reboot remain active).
   - `consecutive_fails >= 3`: enters **`RECOVERY MODE`**.
3. **Manual Force-Recovery:** Press **`BOOT` (`GPIO 0`)** while the start animation shows, or hold it right after releasing RESET. Do not hold it during RESET or power-on: GPIO 0 low at reset starts the chip's USB download mode.
4. **Recovery Actions (zero internet needed):** Tail of RAM boot log, `/storage/diag_last.txt` snapshot saved automatically, **`Restore`** (fallback order: `cfg_bin -> cfg_prev -> /storage/config_backup.bin -> defaults`), **`Rollback`** (alternate valid `ota_x` slot), and **`Reboot`** (clears `consecutive_fails` and `safe_mode_requested`). `SafeMode` is intentionally hidden when already in `RECOVERY` or `SAFE_MODE` to avoid confusion with normal reboot.
5. **OTA Power-Loss Recovery (`rlp_txn/txn`):** Interrupted downloads/flashes recover cleanly to `ABORTED` (running slot untouched); reverted `PENDING_VERIFY` images recover to `ROLLED_BACK`. See `OTA_TRANSACTION_SYSTEM.md`.
6. **Serial Recovery Procedure:** Flash `dist\OverSeer-Merged.bin` to `0x0` with `esptool --chip esp32 --port COM3 write-flash 0x0 dist\OverSeer-Merged.bin`.
