# SD_STORAGE_ARCHITECTURE.md — OverSeer

## Three-Tier Storage Model
```text
RL_STORAGE
 ├── NVS (16 KB internal, trusted source of truth)
 │    ├── rlp_cfg  : Config v4 blob (CRC32) + cfg_prev fallback
 │    ├── rlp_sys  : Boot state (count, crash fails, slot, prev_good, safe_mode)
 │    ├── rlp_txn  : OTA transaction record (CRC32)
 │    ├── rlp_keys : Key version + persistent revocation list
 │    └── rlp_sec  : Isolated write-only GitHub PAT (never backed up/exported)
 │
 ├── SPIFFS (/storage, 345 KB usable internal flash)
 │    ├── release_pub.pem / release_pub.bak   (protected)
 │    ├── pending_pub.pem / pending_pub.tmp   (protected)
 │    ├── config_backup.bin / .tmp            (protected, atomic swap)
 │    ├── boot.log / update_hist.log          (protected, size-capped rotation)
 │    └── diag_last.txt                       (protected boot/manual snapshot)
 │
 └── microSD (/sdcard, optional VSPI: SCK=18, MOSI=23, MISO=19, CS=5)
      ├── /sdcard/firmware/   (staged firmware binaries + manifests + .sig)
      ├── /sdcard/backups/    (config & diagnostic report backups)
      ├── /sdcard/libs/       (verified resource/metadata bundles)
      ├── /sdcard/apps/       (future application data packages)
      ├── /sdcard/reports/    (exported logs & CSV/JSON reports)
      └── /sdcard/recovery/   (offline recovery assets)
```

## Reliability Rules
1. **SD is strictly optional:** Missing or failed microSD never blocks boot, never fails the offline health gate, and never crashes `storage_manager`.
2. **Never store sole copies of critical state on SD:** Boot state, config, OTA transactions, PAT, and key revocation remain in internal NVS.
3. **SPIFFS operates independently:** Low-space warning triggers below `48 KB` free; stale `.tmp` and `.part` files are cleaned on boot.
4. **Atomic writes & copies:** `rlp_storage_write_atomic()` and `rlp_storage_copy_file()` write to `<path>.tmp`, flush, close, and `rename()` so power loss never leaves half-written files.
5. **Protected file guard:** `rlp_storage_is_protected()` blocks ordinary deletion via both touchscreen and Web UI.
6. **Ready APIs (`storage_manager.h`, `sd_driver.h`):** `rlp_storage_sd_available()`, `rlp_storage_sd_mount()`, `rlp_storage_sd_unmount()`, `rlp_storage_ensure_sd_layout()`, `rlp_sd_get_space_mb()` (real total + free MB via `esp_vfs_fat_info()`).
