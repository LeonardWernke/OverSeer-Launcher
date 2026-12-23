# ARCHITECTURE.md — OverSeer Foundation v1.0

## System Overview
OverSeer is a native **ESP-IDF 5.5.3 + LVGL 8.3** dual-OTA network bootloader and modular operating foundation targeting the Sunton **ESP32-2432S024R** (revision 3.1, 240 MHz dual-core, 4 MB flash, ILI9341 HSPI display, XPT2046 resistive touchscreen, optional microSD).

```text
+----------------------------------------------------------------------+
|                        UI & Administration                           |
|  app_ui.c (STD / BIG modes, Theme Maker)  |  web_server.c (PIN/CSRF) |
+----------------------------------------------------------------------+
|                       Core Foundation Services                       |
|  system_manager   diagnostics_manager   logging_manager              |
|  configuration_manager (v4 CRC32)       storage_manager (NVS/SPIFFS) |
|  network_manager (STA + backoff)        github_manager (HTTPS TLS)   |
|  update_manager / ota_txn_logic / crypto_verify / manifest_logic     |
|  module_manager (lifecycle + resource/permission declarations)       |
|  modular_managers (lib / app / resource-package registries)          |
+----------------------------------------------------------------------+
|                        Hardware Drivers (HAL)                        |
|  ili9341_driver (HSPI + LEDC BL) | xpt2046_driver | sd_driver (VSPI) |
+----------------------------------------------------------------------+
|             ESP32 Hardware & Official ESP-IDF Bootloader             |
|  ROM 0x0 -> 2nd-stage bootloader 0x1000 -> otadata 0xE000 -> ota_0/1 |
+----------------------------------------------------------------------+
```

## Hardware Allocation (`hardware/board_cyd_2432s024r.h`)
| Subsystem | Bus / Pin Assignment |
| :--- | :--- |
| Display (`ILI9341`) | HSPI: `SCLK=14`, `MOSI=13`, `MISO=12`, `CS=15`, `DC=2`, `BL=27` (LEDC PWM) |
| Touch (`XPT2046`) | Shared HSPI: `CS=33`, `IRQ=36` (57-byte burst + `0x80` PENIRQ re-enable) |
| microSD (optional) | VSPI: `SCK=18`, `MOSI=23`, `MISO=19`, `CS=5` |
| Onboard RGB LED | `R=4`, `G=16`, `B=17` (active LOW) |
| LDR / BOOT | `LDR=34` (ADC), `BOOT=0` |
| Expansion (`CN1`/`P3`) | `I2C SDA=21`, `SCL=22`, `IN=35` |
| Power | USB 5 V (no battery fuel gauge or ADC divider fitted) |

## Flash Partition Layout (`partitions/partitions_launcher_4mb.csv`)
| Partition | Offset | Size | Purpose |
| :--- | :---: | :---: | :--- |
| `nvs` | `0x009000` | 16 KB | Config (`rlp_cfg`), boot state (`rlp_sys`), OTA txn (`rlp_txn`), key revocation/ver (`rlp_keys`), isolated secrets/app name (`rlp_sec`), SD backup records (`rlp_bkp`) |
| `phy_init` | `0x00D000` | 4 KB | RF PHY calibration |
| `otadata` | `0x00E000` | 8 KB | Active slot selector |
| `ota_0` | `0x010000` | 1344 KB (`0x150000`) | Home slot (launcher only) |
| `ota_1` | `0x170000` | 2624 KB (`0x290000`) | App & staging slot (large apps + launcher trial run) |
| `seerfs` | `0x160000` | 64 KB | Keys, backups, logs, diagnostic snapshots |

The firmware detects at run time whether `ota_0` and `ota_1` differ in size (home layout vs legacy equal-size `partitions/partitions_dual_ota_4mb.csv`). Backup launchers are kept on SD under `/launcher`. Moving an existing board to the new layout requires USB once (`scripts/migrate_layout.py`).

## Module Lifecycle (`firmware/core/module_manager/module_manager.h`)
Metadata-only OS registry (native downloadable executable plugins remain **disabled**):
`DISCOVERED -> VALIDATING -> DEPENDENCIES_CHECKED -> INITIALIZING -> SELF_TEST -> READY -> RUNNING -> STOPPING -> OFFLINE`.

Every registered module declares `id`, `title`, `version`, `phase_label`, `hw_note`, `gpio_pins`, `deps`, `min_fw_ver`, `flash_est_kb`, `ram_est_kb`, `permissions`, `build_profile`, and `lifecycle`.
