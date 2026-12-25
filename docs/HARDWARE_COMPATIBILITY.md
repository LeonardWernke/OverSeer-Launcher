# Hardware compatibility

There is one firmware for each chip, and one more for boards without a screen. It finds out at the start which board it runs on.

| Board | Build target | Display | Touch | State |
| :--- | :--- | :--- | :--- | :--- |
| `ESP32-2432S024R`, also `2432W328R` | `cyd_2432s024r_phase1` | ILI9341 320x240 | XPT2046 | **S024R tested on hardware.** With the common firmware so far only: install over USB, choice of the picture, touch calibration, restarts |
| `ESP32-2432S028R`, one USB socket | same | ILI9341 320x240 | XPT2046, own pins | Builds |
| `ESP32-2432S028R`, two USB sockets | same | like above, inverted | XPT2046, own pins | Builds |
| `ESP32-2432W328C`, `2432S024C` | same | ILI9341 320x240 | CST816, CST820 | Builds |
| `ESP32-2432S032R` | same | ST7789 320x240 | XPT2046 | Builds |
| `ESP32-2432S032C` | same | ST7789 320x240 | GT911 | Builds |
| `ESP32-3248S035R` | same | ST7796 480x320 | XPT2046 | Builds |
| `ESP32-3248S035C` | same | ST7796 480x320 | GT911 | Builds |
| LCDWIKI `ES3C28P` (ESP32-S3, 16 MB) | `esp32s3` | ILI9341 320x240 | FT6336 | Builds |
| LilyGO T-Deck (ESP32-S3, 16 MB) | `esp32s3` | ST7789 320x240 | GT911 | Builds |
| Any ESP32 with 4 MB, no screen | `headless` | none | none | Tried on the S024R, with its screen dark. [More](HEADLESS.md) |
| Any ESP32-S3 with 16 MB, no screen | `headless_s3` | none | none | Builds |

**"Builds" means exactly that: nobody has started it on the board yet.** The pins come from the board files of [bmorcelli/Launcher](https://github.com/bmorcelli/Launcher). Keep a backup of the original firmware (`esptool read_flash`) before you try one. Reports are welcome.

```powershell
pio run -t upload --upload-port COM5              # every ESP32 board
pio run -e esp32s3 -t upload --upload-port COM5   # every ESP32-S3 board
```

One file for both chips is not possible: they run different machine code.

## How the board is found
1. **Touch chip:** the launcher asks on all places where one of these boards has it. The answer also tells which pin the light is on.
2. **Panel:** its identification tells the driver and the size of the screen.
3. **The panel does not say what it is:** at the first start the launcher shows four pictures in turn, six seconds each. Press **BOOT** when one is right, or touch the screen. Right means: white text on black, not mirrored.

The result is kept, in case a part does not answer at a later start. **Settings > System > Board** shows it. Tap it twice to look for everything again at the next start.

## How the board is controlled
| Found | Control |
| :--- | :--- |
| A touch chip | Touch. The first start asks for four taps in the corners, which also finds out how the touch glass is turned |
| T-Deck | Its keyboard types, its trackball moves a frame and presses. Together with touch, or alone if the touch chip does not answer |
| Neither | The **BOOT** button: a short press moves the frame to the next button, holding it for 0.6 seconds and letting go presses, holding it for 2.5 seconds goes back. Boards with touch can use this too |

Mouse and keyboard of a computer work on every board through **Screen** on the web page. The ESP32 has no USB for a keyboard or mouse of its own. The ESP32-S3 has, but the launcher does not use it.

- Wrong colors: **Settings > Screen > Screen colors**. The two kinds of `2432S028R` cannot always be told apart, so this can be needed there.
- An update made for one chip is refused by the other: `generate_manifest.py --board <id>`, with `RLP_HW_COMPAT_ID` from `hardware/board.h`. For the ESP32 it is `ESP32-2432S024R` on all boards, so that launchers from before the common firmware accept the update.
- **Large apps** (more than 2624 KB with data) and the **display fixes** work only on the S024R. The 16 MB boards have 14912 KB for apps instead.
- The T-Deck's radio, and PSRAM on both ESP32-S3 boards, are not used.
- New board: see the comment in `hardware/board.h`.

# The tested board: `ESP32-2432S024R`

## Physically verified target unit (`COM5`, 2026-12-20)
- **SoC:** `ESP32-D0WD-V3` (revision `v3.1`), Dual Core @ 240 MHz
- **SRAM:** 520 KB internal (~320 KB usable heap), **no PSRAM**
- **Flash:** **4 MB** (32 Mbit, Manufacturer `0x20`, Device `0x4016`, `3.3 V`)
- **USB-UART Bridge:** `CH340` (`VID:PID 1A86:7523`) — no native USB Host/OTG

## Pin assignments (`hardware/board_cyd_2432s024r.h`)
| Subsystem | Bus | GPIOs | Verified Notes |
| :--- | :--- | :--- | :--- |
| Display (`ILI9341` 240×320) | HSPI (`SPI2_HOST`) | `MISO=12`, `MOSI=13`, `SCLK=14`, `CS=15`, `DC=2`, `RST=-1`, `BL=27` | `GPIO 12` is strapping pin (**keep LOW at boot**). Panel ID4 (`0xD3`) is probed at boot. |
| Touch (`XPT2046` resistive) | Shared HSPI | `CS=33`, `IRQ=36`, shared `12/13/14` | Same wires as the display |
| MicroSD (optional) | VSPI (`SPI3_HOST`) | `SCK=18`, `MISO=19`, `MOSI=23`, `CS=5` | Absent card is handled gracefully as `"optional: not fitted"`. |
| RGB LED (common anode) | GPIO | `R=4`, `G=16`, `B=17` | **Active LOW** (`0 = ON`, `1 = OFF`). |
| LDR Light Sensor | ADC1_CH6 | `34` | Input-only, no internal pull-up. |
| Speaker Amp (`P4`) | DAC2 | `26` | Reserved (unused in Phase 1). |
| BOOT Button | Strapping | `0` | Low right after the start: offline Recovery Mode. During the start animation: start menu. Low during RESET or power-on: USB download mode of the chip. |
| Expansion (`CN1`/`P3`) | Breakout | `21` (`SDA`), `22` (`SCL`), `35` (input-only) | Verify PCB silkscreen before soldering external hardware. |

## Known hardware limitations
- **No onboard battery fuel gauge / voltage divider** (dashboard displays `PWR:USB`).
- **No PSRAM** (keep LVGL draw buffer compact at `320×16×2 = 10 KB`).
- **No 5 GHz Wi-Fi / no native USB OTG / only 2–4 spare exposed GPIOs.**
