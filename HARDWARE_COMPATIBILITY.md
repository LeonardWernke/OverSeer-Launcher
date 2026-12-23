# Hardware Compatibility — `ESP32-2432S024R` (CYD)

## Physically Verified Target Unit (`COM5`, 2026-12-20)
- **SoC:** `ESP32-D0WD-V3` (revision `v3.1`), Dual Core @ 240 MHz
- **SRAM:** 520 KB internal (~320 KB usable heap), **no PSRAM**
- **Flash:** **4 MB** (32 Mbit, Manufacturer `0x20`, Device `0x4016`, `3.3 V`)
- **USB-UART Bridge:** `CH340` (`VID:PID 1A86:7523`) — no native USB Host/OTG

## Pin Assignments (`hardware/board_cyd_2432s024r.h`)
| Subsystem | Bus | GPIOs | Verified Notes |
| :--- | :--- | :--- | :--- |
| Display (`ILI9341` 240×320) | HSPI (`SPI2_HOST`) | `MISO=12`, `MOSI=13`, `SCLK=14`, `CS=15`, `DC=2`, `RST=-1`, `BL=27` | `GPIO 12` is strapping pin (**keep LOW at boot**). Panel ID4 (`0xD3`) is probed at boot. |
| Touch (`XPT2046` resistive) | Shared HSPI* | `CS=33`, `IRQ=36`, shared `12/13/14` | *Override `-DRLP_TOUCH_SHARED_HSPI=0` for `25/32/39` clone PCBs. |
| MicroSD (optional) | VSPI (`SPI3_HOST`) | `SCK=18`, `MISO=19`, `MOSI=23`, `CS=5` | Absent card is handled gracefully as `"optional: not fitted"`. |
| RGB LED (common anode) | GPIO | `R=4`, `G=16`, `B=17` | **Active LOW** (`0 = ON`, `1 = OFF`). |
| LDR Light Sensor | ADC1_CH6 | `34` | Input-only, no internal pull-up. |
| Speaker Amp (`P4`) | DAC2 | `26` | Reserved (unused in Phase 1). |
| BOOT Button | Strapping | `0` | Hold LOW at power-on to force Offline Recovery Mode. |
| Expansion (`CN1`/`P3`) | Breakout | `21` (`SDA`), `22` (`SCL`), `35` (input-only) | Verify PCB silkscreen before soldering external hardware. |

## Known Hardware Limitations
- **No onboard battery fuel gauge / voltage divider** (dashboard displays `PWR:USB`).
- **No PSRAM** (keep LVGL draw buffer compact at `320×16×2 = 10 KB`).
- **No 5 GHz Wi-Fi / no native USB OTG / only 2–4 spare exposed GPIOs.**
- **Clone variation:** 2.8" `ESP32-2432S028R` uses `BL=21` and split touch SPI (`25/32/39`); override via `board_cyd_2432s024r.h` flags if needed.
