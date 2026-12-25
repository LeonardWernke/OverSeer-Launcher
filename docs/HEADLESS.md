# Boards without a screen

OverSeer also runs on a plain ESP32 board without a screen. You use it from a browser, and over USB for the first setup.

| Chip | Flash | Build target |
| :--- | :--- | :--- |
| ESP32 | 4 MB | `headless` |
| ESP32-S3 | 16 MB | `headless_s3` |

**State:** `headless` was tried on one board, an `ESP32-2432S024R` whose screen stayed dark. `headless_s3` builds, nobody has started it yet.

## Install and connect

1. Open the web installer in Chrome or Edge. Tick **The board has no screen**, then **Install**.
2. When it is done, the page asks for your Wi-Fi network, its password and a PIN. They go over the USB cable, straight to the board. ESP32 boards need a 2.4 GHz network.
3. The page shows the address of the board, its PIN and the fingerprint of its certificate. Open the address, compare the fingerprint with the one the browser shows, and enter the PIN.

If the board has OverSeer already, use **Options > Set up over USB**.

Without the installer, any serial monitor with 115200 baud works. Type `scan`, then `join NAME`. Type `help` for all commands.

Without Wi-Fi at home, hold **BOOT** for 3 seconds, or type `hotspot on`. `hotspot` shows the name and the password. This network stays until you switch it off.

## Commands

| Command | What it does |
| :--- | :--- |
| `status` | Address, networks, certificate, card, app |
| `scan`, `join NAME` | Wi-Fi. `join` asks for the password and does not show it |
| `pin`, `pin set`, `pin random` | PIN of the web page |
| `hotspot on`, `hotspot off`, `web on`, `web off` | The board's own network, the web page |
| `vpn`, `vpn set`, `vpn on`, `vpn off`, `vpn forget` | [Access from outside](REMOTE_ACCESS.md) with WireGuard |
| `relay`, `relay ADDRESS`, `relay on`, `relay off`, `relay forget` | [Access from outside](REMOTE_ACCESS.md#relay) over a relay. Shows the link, which is a key |
| `card on`, `card off`, `card SCK MISO MOSI CS` | SD card, off at first |
| `app`, `app start`, `app auto 10`, `app stay`, `app return` | The installed app, its autostart, and what RESET does |
| `unsigned on`, `unsigned off`, `key`, `update` | Apps without a signature, the update key, launcher updates |
| `vault`, `unlock` | Open the secrets vault or a locked board |
| `files` | For the page **Files** of the web installer: the files on the card, over USB |
| `log`, `restart`, `restart safe`, `rollback`, `wipe` | When something is wrong |

## SD card

OverSeer does not know what is connected to the pins, so it uses none until you say so. `card on` takes the usual pins: SCK 18, MISO 19, MOSI 23, CS 5 on the ESP32, and 12, 13, 11, 10 on the ESP32-S3. For others, type the four numbers. Pins that the flash or the USB port need are refused.

## What is different

- There is no app list on the board: LauncherHub has no group for boards without a screen. Send the `.bin` file with the web page, or give its address.
- What needs a finger on the screen elsewhere goes over USB here: allowing unsigned apps, approving an update key, opening the vault. The web page cannot do it. **Whoever has the USB cable has full control**, as on every ESP32 board.
- Monitor, touch in the browser, display fixes and large apps are not there. The **Screen** tab is not there either. The board can [send files to another board](REMOTE_ACCESS.md#from-one-board-to-another), but not show its screen.
- An update for a board with a screen is refused, and the other way round.
