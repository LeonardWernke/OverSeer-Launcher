# REPOSITORY_CONFIGURATION.md

## Default repository
- **Owner and repository:** empty. Set your own before the first update.
- **Branch:** `main`
- **Channel:** `stable` (`stable` skips prereleases; `beta` / `dev` include them)

All fields are editable directly on the touchscreen under **REPOSITORY**, persisted with CRC32 inside NVS `rlp_cfg`.

## Optional Private Repository Access (PAT)
- Enter a fine-grained read-only GitHub token in the masked `Optional PAT` field under **REPOSITORY**.
- Stored strictly in isolated NVS namespace **`rlp_sec`**, never included in `config_backup.bin`, never printed to logs, and removable via **SETTINGS → Clear PAT**.
- Public repositories require **no token**.

## Offline Resilience
- All core screens, diagnostics, storage management, touch calibration, and recovery operate identically with Wi-Fi off or GitHub unreachable.
