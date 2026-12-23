# MODULE_ARCHITECTURE.md

## Four Modular Registries
1. **Library Manager** (`modular_managers.c`): Static compiled dependencies (`ESP-IDF 5.5.3`, `LVGL 8.3`, `mbedTLS`, `cJSON`, `ESP-HTTPD`, `FreeRTOS`) with `id`, version, compat, license, `min_fw_ver`, `deps`, and `error_msg`.
2. **Application Manager** (`modular_managers.c`): Registers built-in apps (`sys_info`, `wifi_mgr`, `gh_updater`, `web_ui`, `theme_mkr`, `file_mgr`, `hw_diag`, `recovery`) with `id`, version, HW/FW reqs, `deps`, `enabled`, `available`, and `rlp_apps_find()`.
3. **Module Manager** (`module_manager.c`): Tracks all 15 future hardware/cyber modules, planned phase, hardware notes, and dependency/GPIO conflict checks (`hardware_manager.c`).
4. **Repository Package Manager** (`modular_managers.c`): `rlp_pkg_parse_json()` + `rlp_pkg_validate_manifest_entry()` validates manifest entries (`firmware | config | data`, target board, `min_fw_ver`, 64-char SHA-256) and rejects arbitrary native executable plugins.

## Critical Architectural Constraint
Classic `ESP32-WROOM-32` / `ESP32-D0WD-V3` executes flash-mapped XIP code without an MMU/PSRAM and **cannot safely run arbitrary downloaded native machine code** at runtime. Expandable delivery uses:
- Verified A/B OTA firmware releases (for compiled native modules), and
- Validated data/config packages in `/storage` or `/sdcard` (IR libraries, pinouts, OUI tables, profiles).
