# Hardware Compatibility

| Board | Build target | Display | Touch | State |
| :--- | :--- | :--- | :--- | :--- |
| `ESP32-2432S024R`, also `2432W328R` | `cyd_2432s024r_phase1` | ILI9341 320x240 | XPT2046 | **S024R tested on hardware** |
| `ESP32-2432S028R`, one USB socket | `cyd_2432s028r` | ILI9341 320x240 | XPT2046, own pins | Builds |
| `ESP32-2432S028R`, two USB sockets | `cyd_2432s028r_2usb` | like above, inverted | XPT2046, own pins | Builds |
| `ESP32-2432W328C`, `2432S024C` | `cyd_2432w328c` | ILI9341 320x240 | CST816, CST820 | Builds |
| `ESP32-2432S032R` | `cyd_2432s032r` | ST7789 320x240 | XPT2046 | Builds |
| `ESP32-2432S032C` | `cyd_2432s032c` | ST7789 320x240 | GT911 | Builds |
| `ESP32-3248S035R` | `cyd_3248s035r` | ST7796 480x320 | XPT2046 | Builds |
| `ESP32-3248S035C` | `cyd_3248s035c` | ST7796 480x320 | GT911 | Builds |
| LCDWIKI `ES3C28P` (ESP32-S3, 16 MB) | `es3c28p` | ILI9341 320x240 | FT6336 | Builds |
| LilyGO T-Deck (ESP32-S3, 16 MB) | `tdeck` | ST7789 320x240 | GT911 | Builds |

**"Builds" means exactly that: nobody has started it on the board yet.** The pins come from the board files of [bmorcelli/Launcher](https://github.com/bmorcelli/Launcher). Keep a backup of the original firmware (`esptool read_flash`) before you try one. Reports are welcome.

```powershell
pio run -e cyd_2432s028r -t upload --upload-port COM5
```

- The first start asks for four taps in the corners. That also finds out how the touch glass is turned.
- Wrong colors: **Settings > Advanced > Screen colors**.
- An update made for one board is refused by the others: `generate_manifest.py --board <id>`, with the id from the board's header in `hardware/`.
- **Large apps** (more than 2624 KB with data) and the **display fixes** work only on the S024R. The 16 MB boards have 14912 KB for apps instead.
- The T-Deck's keyboard, trackball and radio, and PSRAM on both ESP32-S3 boards, are not used.
- New board: see the comment in `hardware/board.h`.

# The tested board: `ESP32-2432S024R`

## Physically Verified Target Unit (`COM5`, 2026-12-20)
- **SoC:** `ESP32-D0WD-V3` (revision `v3.1`), Dual Core @ 240 MHz
- **SRAM:** 520 KB internal (~320 KB usable heap), **no PSRAM**
- **Flash:** **4 MB** (32 Mbit, Manufacturer `0x20`, Device `0x4016`, `3.3 V`)
- **USB-UART Bridge:** `CH340` (`VID:PID 1A86:7523`) — no native USB Host/OTG

## Pin Assignments (`hardware/board_cyd_2432s024r.h`)
| Subsystem | Bus | GPIOs | Verified Notes |
| :--- | :--- | :--- | :--- |
| Display (`ILI9341` 240×320) | HSPI (`SPI2_HOST`) | `MISO=12`, `MOSI=13`, `SCLK=14`, `CS=15`, `DC=2`, `RST=-1`, `BL=27` | `GPIO 12` is strapping pin (**keep LOW at boot**). Panel ID4 (`0xD3`) is probed at boot. |
| Touch (`XPT2046` resistive) | Shared HSPI | `CS=33`, `IRQ=36`, shared `12/13/14` | Same wires as the display |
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
