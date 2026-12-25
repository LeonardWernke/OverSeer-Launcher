# Features

| | |
| :--- | :--- |
| **Get apps** | On the `ESP32-2432S024R`, starts with **Picks**: apps with a build for this board. Also browse the [LauncherHub](https://launcherhub.net) list with descriptions, on the screen or the web page, then install, or download several to the SD card in the background. Downloads go on after a restart |
| **Updates for apps** | Looks about once a day for newer versions of the apps on the SD card that came from the list, and downloads them all with one button |
| **Search** | Find apps, web pages, infrared codes, pictures, sounds, scripts and more on GitHub, GitLab, the Internet Archive and npm, at any https address, in the app list and on the SD card, and download them to the card |
| **App switcher** | Installed apps stay on the SD card. Switch to another one in about 10 to 20 seconds, with its data |
| **Manage apps** | See the installed version, check for updates, go back to an older version, or remove the app with its data |
| **Compatibility** | Each app gets its own settings partition and the data partitions it expects. For apps with a separate build for this board, OverSeer picks that one, so touch works |
| **Other sources** | `.bin` files on the SD card, any `https://` address, or a file sent straight from your browser |
| **App data** | Apps that need SPIFFS, LittleFS or FAT get their own partition. Save, restore, clear or resize it |
| **Keeps your data** | The old app's data goes to the SD card before a new app replaces it, and returns with the app |
| **Files** | Copy, move, rename and delete on the SD card, on the screen or in the browser |
| **Web access** | Over your Wi-Fi or the board's own hotspot. Always HTTPS, always with a PIN |
| **Your hotspot** | Choose its name and password, or hide it |
| **Secrets vault** | Encrypt saved passwords, token and keys with a passphrase that the board asks for at each start. New, off by default, [tested on a board only in part](VAULT_BOARD_TEST.md). [How it works](USER_MANUAL.md#secrets-vault) |
| **Backup of all settings** | One encrypted file on the SD card, with Wi-Fi, keys, lock and vault. A code on paper opens it, also on another board. [How it works](USER_MANUAL.md#backup-of-the-settings) |
| **Encrypted files** | With the vault on, encrypt single files on the SD card. Saved app data is encrypted by itself. A code on paper opens them on a PC. [How it works](USER_MANUAL.md#encrypted-files) |
| **Privacy** | No account, no tracking, another hardware address in each Wi-Fi network. [What leaves the board](PRIVACY.md) |
| **Remote access** | Reach the web page from outside through your own private network, without an open router port: with WireGuard in the board, a relay that cannot read along, or a bridge on a computer. [How](REMOTE_ACCESS.md) |
| **Other board** | Send files to another OverSeer board, and see and control its screen. New, [not tried with two boards yet](REMOTE_ACCESS.md#from-one-board-to-another) |
| **Boards without a screen** | A version for a plain ESP32 or ESP32-S3, set up over USB and used from the browser. New, [tried on one board](HEADLESS.md) |
| **Safe updates** | With your key approved, only signed launcher updates install. Without one, the board warns first. A bad one rolls back by itself |
| **Recovery** | Press BOOT while the eye shows and choose Recovery. BOOT alone controls it, also with a broken touch panel. The bootloader repairs a damaged partition table and stops an app that crashes again and again. A crash of OverSeer leaves a report on the screen and the SD card. A launcher backup is kept on the SD card |
| **Radio switches** | Keep newly installed apps from starting Wi-Fi or Bluetooth, and all apps from using the coloured light. [Limits](KNOWN_ISSUES.md) |
| **Display fixes** | Corrects a known sideways picture during the install, and can turn apps by 180 degrees |
| **RESET button** | Brings OverSeer back, or stays in the app: your choice |
| **Live screen** | See OverSeer's screen in the browser and use it with mouse and keyboard. For running apps: [build them with OverSeer Link](APP_LINK.md), one command on your PC |
| **App monitor** | See the screen of finished apps in the browser, over USB or for some apps over Wi-Fi, and end any app with BOOT. New, off by default, [tried with few apps](KNOWN_ISSUES.md) |
| **Lock** | Lock the board from the web page or the screen. It stays locked after a restart until your code is entered. **Lock when dark** locks only the screen when the display goes dark |
| **Self-destruct** | Erase the board from the web page, or by itself when you do not check in. Off until you set a code at the screen |
| **Clock** | Time in the title bar and a large ASCII clock, with time zones and summer time |
| **Comfort** | Autostart, screen sleep or an idle eye, upright picture, four themes. Accessibility: large buttons and text, high contrast, longer messages, steady touch, and control with the BOOT button alone. Ready about 1.5 s after a return from an app; the start animation can be switched off |

## How it fits into 4 MB

```text
0x010000  [ OverSeer            1344 KB ]
0x160000  [ launcher files        64 KB ]
0x170000  [ app + its data      2624 KB ]
```

**Large apps** get the launcher's part as well, 3884 KB in all. OverSeer then waits on the SD card while the app runs, and RESET brings it back in about 12 seconds.

The launcher changes the partition table for each app, so an app gets the data areas it expects. If power fails during that change, the bootloader puts a working table back. Details: [PARTITION_LAYOUT.md](PARTITION_LAYOUT.md).

**Limits:** one installed app at a time; plain ESP32 images only; no USB drive mode, because the board's USB port is a serial converter. Of the 34 apps in the LauncherHub "CYD" list on 22 December 2026, 28 fit next to the launcher, and 5 more fit as large apps.

## What is tested

Tested on the board: app list, downloads that go on after a restart or a broken connection, the update check for apps, the Wi-Fi and Bluetooth switches with one app, installs from the internet and SD card (up to 4 MB images with data), data save and restore, file manager, return with RESET and with BOOT, the app monitor with two apps (picture over USB, end with BOOT and over USB), a large app (Tactility with its data) with interrupted switches and a damaged copy, HTTPS page and its PIN lock (before it counted for each device), the brightness slider, waking the dark display by touch, and staying signed in during a download.

Not tested on the board yet: most of the [secrets vault checklist](VAULT_BOARD_TEST.md), restoring a launcher copy, the picture of an app over a home Wi-Fi and for hours, the Search tab, a real self-destruct, how corrected and turned pictures look, most web page actions after login, a device joining the hotspot, a signed launcher update on the new flash layout, and how each third-party app runs. Known problems: [KNOWN_ISSUES.md](KNOWN_ISSUES.md).
