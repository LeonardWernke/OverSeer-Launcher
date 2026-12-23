# Bootloader Strategy (`bootloader/`)

OverSeer **uses the official ESP-IDF second-stage bootloader** rather than a custom replacement bootloader.

Why:
- Built-in Flash/SHA-256 segment verification
- Native `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` automatic rollback on failed `PENDING_VERIFY` boots
- Proven compatibility with ESP32-D0WD-V3 ROM boot (`0x1000`) and partition table (`0x8000`)
- Configured directly via `firmware/configs/sdkconfig.defaults`

Do not place custom ROM/bootloader forks here unless a future phase requires custom eFuse secure boot or partition signing.
