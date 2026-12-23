# TODO — Phase 2 Roadmap (Do Not Start Until Phase 1 Passes Sign-Off)

- [ ] Flash Phase 1 `.bin` onto `ESP32-2432S024R` (`COM5`) and confirm `LCD ID4`, touch orientation, and Recovery Mode via holding `BOOT`.
- [ ] Add interactive 4-point XPT2046 touchscreen calibration screen inside `Settings` (persist to `cfg->touch_cal`).
- [ ] Test actual A/B OTA rollback by flashing a test image to `ota_1` that skips `rlp_update_mark_healthy()` and verifying automatic bootloader rollback to `ota_0`.
- [ ] Phase 2: Implement `Files` (SPIFFS/SD browser), `Wi-Fi` (passive diagnostics), `Bluetooth` (BLE diagnostics), and `Network` modules inside `firmware/modules/`.
- [ ] Phase 3: Add `Infrared` + `NFC/RFID` expansion drivers.
- [ ] Phase 4–7: `Sub-GHz`, `nRF24`, `GPS`, `W5500`, `ESP32-S3` USB bridge, `SDR` companion, `AI Lab`.
