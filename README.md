<div align="center">

<img src="docs/images/boot-eye.gif" alt="ASCII eye that looks around while OverSeer starts" width="320">

# OverSeer

**An app launcher for ESP32 touch boards.<br>Pick an app, install it over Wi-Fi, start it with one tap. RESET brings you back.**

[![CI](../../actions/workflows/ci.yml/badge.svg)](../../actions/workflows/ci.yml)

### [Install from your browser](https://leonardwernke.github.io/OverSeer-Launcher/)

[Manual](docs/USER_MANUAL.md) · [Features](docs/FEATURES.md) · [Known issues](docs/KNOWN_ISSUES.md) · [Changes](docs/CHANGELOG.md) · [All documents](docs/README.md)

</div>

![Screens: Home, Get apps, app info, install, Downloads, My apps, installed app, Advanced, Files, Settings, Web access, idle eye](docs/images/screens.png)

*From the project's screen simulator, with sample data.*

> [!WARNING]
> **Beta.** Tested on one board model, the `ESP32-2432S024R`. On the other boards nobody has tried it yet. The secrets vault is experimental. Make a backup of your board first, and read the [known issues](docs/KNOWN_ISSUES.md).

## What it does

- **Get apps** from a list, the SD card, any `https://` address or your browser.
- **Switch apps** in about 10 to 20 seconds. Apps and their data stay on the SD card.
- **Use it from a browser:** manage apps and files, and see the live screen. Always HTTPS, always with a PIN.
- **Recover:** the bootloader repairs a damaged partition table and stops an app that crashes again and again.
- **Stay private:** no account, no tracking.

[All features, limits and what is tested](docs/FEATURES.md)

## Boards

Made for the **Sunton `ESP32-2432S024R`** (2.4" "CYD", 4 MB flash). Nine more boards build, but are [not tested yet](docs/HARDWARE_COMPATIBILITY.md).

## Get started

1. Open the [web installer](https://leonardwernke.github.io/OverSeer-Launcher/) in Chrome or Edge and plug in the board. **A clean install erases the board**, not the SD card. Keep the backup option on.
2. On the board, tap the four corners if it asks for calibration.
3. **Settings > Connection > Wi-Fi > Scan**, pick your network, enter the password, tap **Join**.
4. **Settings > Security > Unsigned apps**, if you want apps from the list. Read the warning below first.
5. **Get apps**, choose one, tap **Install**, then **Start** on Home.

An SD card (FAT32) is optional, but app data can only be kept with one. If the board runs RL Phantom 2.4, use `scripts/migrate_layout.py` instead: it makes a backup and keeps the settings.

## Before you install other people's apps

- An app has **full access to the board**. It can read stored Wi-Fi passwords and change launcher settings, even though it has its own settings partition.
- The LauncherHub list is **not checked** by this project. It includes Wi-Fi attack tools. Use them only on networks and devices you own or may test.
- That is why unsigned apps are off until you turn them on at the screen. The web page cannot do it.

## Build it yourself

You need [PlatformIO](https://platformio.org) and Python 3. This erases the board's settings and installed app:

```powershell
git clone https://github.com/LeonardWernke/OverSeer-Launcher
cd OverSeer-Launcher
.\scripts\build_and_flash.ps1 -Port COM4 -Flash
```

Run the checks before a pull request: `python scripts/host_tests.py`. More: [Building](docs/BUILD_INSTRUCTIONS.md).

<details>
<summary>What is in each folder</summary>

| Path | Content |
| :--- | :--- |
| `firmware/core` | Installer, app list, flash space, updates, network, web page |
| `firmware/ui` | Screens and the ASCII boot eye |
| `firmware/drivers`, `hardware` | Display, touch, board pins |
| `loader` | Small program that swaps OverSeer and a large app |
| `monitor` | Small program that shows and ends finished apps |
| `app_net` | Module that sends the picture over the Wi-Fi of a finished app |
| `tools` | The screen of a running app as one HTML file |
| `bootloader_components` | RESET return, partition table repair and crash guard |
| `scripts` | Build, migration, signing, release and test tools |
| `tests` | C tests that run on a PC |
| `docs` | All documents, with an [index](docs/README.md) |

</details>

## Thanks

The idea of a launcher for many ESP32 apps comes from [bmorcelli/Launcher](https://github.com/bmorcelli/Launcher), and the app list from LauncherHub. OverSeer is a separate project with its own code.

## License

[MIT](LICENSE). Parts by others keep their own licenses: [third-party notices](THIRD_PARTY.md). Want to help? [Contributing](CONTRIBUTING.md) · [Report a security problem](SECURITY.md)
