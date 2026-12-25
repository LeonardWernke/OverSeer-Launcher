# Boot recovery — OverSeer Foundation v1.0

## Boot sequence (`firmware/main/main.c`)
1. `rlp_log_init()` and `RLP_SYS_BOOTING`
2. `rlp_hw_init()` (board revision, CPU 240 MHz, flash size, reset reason, `BOOT` button probe)
3. `rlp_storage_init()` (NVS + SPIFFS + stale `.tmp`/`.part` cleanup + optional microSD)
4. `rlp_crypto_recover_key_files()` (restores `release_pub.pem` from `release_pub.bak` if interrupted)
5. `rlp_update_init()` (validates partitions, `esp_image_verify`, `PENDING_VERIFY`, alternate slot)
6. `rlp_sys_boot_state_load()` + `rlp_txn_load_and_recover()`
7. `rlp_cfg_load()` (`cfg_bin -> cfg_prev -> /storage/config_backup.bin -> defaults`, runs `rlp_cfg_sanitize()`)
8. `init_lvgl()` + boot splash
9. `rlp_diag_run_checks()` + offline boot health gate (`rlp_diag_boot_gate_ok()`)
   - If `ota->pending_verify`, records `RLP_TXN_HEALTH_CHECK` first.
   - **Never requires Wi-Fi, GitHub, SNTP, SD, or touch.**
   - Critical failure on `PENDING_VERIFY` triggers immediate automatic rollback.
10. `rlp_gh_init()`, `rlp_web_init_pin()`
11. Mode decision:
    - **`RECOVERY`:** `BOOT` held right after the start, chosen in the start menu (`BOOT` during the eye animation: OverSeer, the app or Recovery), critical health gate fail, or `consecutive_fails >= 3`. Wi-Fi, GitHub, and Web UI stay OFF; saves `/storage/diag_last.txt`.
    - **`SAFE_MODE`:** `safe_mode_requested` or `consecutive_fails == 2`. Minimum core UI/diagnostics/repair only; Wi-Fi, GitHub, and Web UI stay OFF.
    - **`RUNNING`:** starts Wi-Fi (exponential backoff), non-forcing GitHub checker, marks OTA valid & commits `ota_txn`, clears `consecutive_fails=0`, plays the skippable eye boot animation after power-on, RESET and at the first start (`rlp_ui_boot_finish()`, can be switched off), runs 4-corner calibration only if no usable calibration is saved in NVS (hold `BOOT` for 8 s while running to recalibrate; a new press during calibration skips), starts dashboard & PIN-protected Web UI.

## Crash-reset filtering (`rlp_sys_is_crash_reset`)
- **Counts as failure:** `ESP_RST_PANIC`, `ESP_RST_INT_WDT`, `ESP_RST_TASK_WDT`, `ESP_RST_WDT`.
- **Does NOT count:** `POWERON`, `SW` (intentional restart), `EXT`, `DEEPSLEEP`, `BROWNOUT`.

## Offline recovery controls
Works with zero internet, zero Wi-Fi, zero SD card:
- **`Restore`:** Restores configuration from `/storage/config_backup.bin` (atomic `.tmp` + `rename()`).
- **`Rollback`:** Triggers `esp_ota_mark_app_invalid_rollback_and_reboot()` when `PENDING_VERIFY`, or flips to the alternate valid `ota_x` slot.
- **`Reboot`:** Clears `consecutive_fails` and `safe_mode_requested` and performs a normal restart.
- **`SafeMode`:** Shown only when opened manually from normal `RUNNING` mode (hidden inside `RECOVERY` and `SAFE_MODE` to prevent confusion with `Reboot`).

## Pure boot decision logic (`boot_logic.h/.c`)
- **Zero ESP-IDF dependencies:** `firmware/core/system_manager/boot_logic.h/.c` holds consecutive-failure counting on load (`rlp_boot_apply_load_outcome()`), mode choice (`rlp_boot_choose_mode()`, `rlp_boot_should_enter_recovery()`, `rlp_boot_should_enter_safe_mode()`), and the offline critical health gate (`rlp_boot_gate_eval()`, 32768 B minimum heap).
- Tested on host by `tests/test_boot_logic.c`. ESP reset-reason mapping stays in `rlp_sys_is_crash_reset()`, and persisted NVS layout (`rlp_boot_persist_t`) is unchanged.

## Fault-injection drill builds (non-releasable)
- PlatformIO envs extending the default environment (which remains `cyd_2432s024r_phase1`):
  - `cyd_drill_fail_gate` (`-DRLP_DRILL_FAIL_GATE=1`): when `PENDING_VERIFY` is true, forces the health gate to fail with `"Drill: forced gate fail"` and triggers rollback.
  - `cyd_drill_crash` (`-DRLP_DRILL_CRASH=1`): when `PENDING_VERIFY` is true, calls `abort()` after the health gate and before `rlp_update_mark_healthy()`.
- Each logs a `"DRILL BUILD"` warning at boot and embeds the marker string `RLP_DRILL_BUILD` kept by the linker. Normal builds include none of this code. `scripts/release.py` and `scripts/host_tests.py` refuse any `firmware.bin` containing `RLP_DRILL_BUILD`.

## Serial emergency recovery
```powershell
python -m esptool --chip esp32 --port COM3 --baud 460800 write-flash 0x0 dist\OverSeer-Merged.bin
```
