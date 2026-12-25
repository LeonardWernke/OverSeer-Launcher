# Apps

One app is installed at a time, next to the launcher. **Home** starts it. **RESET** or a power cycle returns to the launcher; a software restart or deep sleep stays in the app.

## Ways to install

| From | Where | Notes |
| :--- | :--- | :--- |
| Picks | **Get apps**, or the web page | Default order on `ESP32-2432S024R`: apps with a build for this board, from their projects or from LauncherHub. Nobody checks them |
| LauncherHub list | **Get apps**, or the web page | Search, sort, read the description, pick a version. **Install** writes it to flash, **Save** keeps the file on the card |
| SD card | **My apps** or **Files** | `.bin` files in `/firmware`; from **Files** any folder works |
| Address | Web page, **Apps** tab | `https://` only |
| Computer or phone | Web page, **Apps** tab | The file goes straight into flash |

Plain app images and full-flash images are accepted. From a full-flash image the launcher takes the app and its data partitions. Everything written is read back and compared before the app can start.

## App data

- An app's data areas are created with the app. **Settings > Apps > App space** shows them and can save, restore, clear or resize them.
- **Keep app data** is on by default. Before another app replaces the current one, its data goes to `/overseer/data` on the SD card. When the same app comes back without files of its own, the data is restored. If saving fails, nothing is replaced.
- **Keep apps on card** is on by default (**Settings > Apps > App space** and the web page). Apps installed from a web address or browser upload are also saved to `/firmware` on the card. Replacing a file removes its old `.sig` sidecar. A card error drops the copy and still finishes the install. A new version of an app from the list replaces its file. Another app with the same name gets a number, such as `Name-2.bin`.
- Each app saved or installed from `/firmware` gets a small `<file>.src` sidecar with its name, source, version, date and app id. Switching back from **My apps** restores the app's name, update info and saved data. If the sidecar's app id matches the image, saved data wins over shipped data. Deleting a file in **My apps** also deletes its `.src` and `.sig`.
- A launcher update uses the same space, so it removes the installed app. Its data is saved first in the same way. The app itself stays as a file in `/firmware`; if there is none, OverSeer writes `<name>-kept.bin` from the installed app. After the update it installs that file again. This needs an SD card and version 2.4.0 or newer before the update.
- **Without data** installs only the app. Use it when an app does not fit with its data files.
- **Settings:** each app gets its own NVS partition (20 KB), so it cannot fill or erase the launcher's settings by accident. The settings stay when the same app is updated, also without an SD card. Two exceptions: an app that needs the last 20 KB of the space shares the launcher's partition, and so does an app that was installed before this version, until it is installed again.

## Manage the installed app

Tap the app on **Home**, or use the **Apps** tab of the web page.

- **Version and update check:** for apps from the LauncherHub list. OverSeer looks once after each start, and whenever you open the screen. It never installs an update by itself. Apps that come straight from their project have no version date: they show **Reinstall** instead.
- **Versions:** install an older or newer one.
- **App data:** save, restore, clear or resize.
- **Remove:** deletes the app, its data and its settings from the board. Copies on the SD card stay.

An app from a file or an address has no version record. If its name is the same as in the list, the newest version is still offered.

## Large apps

An app that does not fit next to OverSeer is installed as a large app, if an SD card is in the board. Nothing has to be chosen. It then has up to **3884 KB** for itself and its data.

- **Start:** OverSeer restarts into a small loader. That copies the app from the card to flash and starts it, in about 12 seconds.
- **Back:** press **RESET**. The loader puts OverSeer back, in about 12 seconds. A power cycle does the same.
- **Keep the card in the board.** `/overseer/HOME.BIN` is OverSeer and `/overseer/APP.BIN` is the first part of the app. Do not delete them.
- **No card at RESET:** the screen says so and waits for it. **BOOT** starts the app again in the meantime.
- **Card lost or changed while a large app is installed:** if the app is in flash at that moment, OverSeer must be written again over USB. Its settings stay. A copy of both files on another card works too.
- Both files are checked with SHA-256. If the copy of the app is damaged, OverSeer comes back and says so.
- The size of the data areas is fixed for large apps.
- Every switch erases and writes 1.4 MB of flash. Flash wears out after roughly 100,000 of them, so this is no problem in normal use.

There is no software back button: OverSeer does not run while an app runs, so only RESET can interrupt an app.

## Signed and unsigned apps

An SD file with a valid `.sig` next to it always installs. A bad signature is always refused. Everything else needs **Settings > Security > Unsigned apps**, which is off by default and can only be changed at the screen.

> **Risk:** an app has full access to the board. It can read stored Wi-Fi passwords and change launcher settings and keys. The LauncherHub list is not checked by this project and includes Wi-Fi attack tools. Use only what you trust, and only on networks and devices you own or may test.

To sign an app:

```text
python scripts/sign_release.py --key <keys_dir>/release_priv.pem --bin my_app.bin --out my_app.bin.sig --app
```

For a full-flash file the signature covers the app image inside it, not the whole file.

## Limits

- App image and data areas together: **2624 KB** (`0x290000`), or 2604 KB with the app's own settings partition. Large apps: **3884 KB** (`0x3CB000`). Launcher: **1344 KB** (`0x150000`).
- Built for the plain ESP32. Images for other chips are refused.
- Up to three data partitions, named differently from the launcher's own.
- **My apps** shows up to 24 files; a folder in **Files** up to 128 entries.
- On 22 December 2026, 28 of the 34 apps in the LauncherHub "CYD" list passed the installer's checks on a PC. Five more are large apps: Cheap Yellow Monster, two versions of Tactility and two of UniGeek. The last one is not an ESP32 image.

## Which apps work

Most apps in the list are built for the 2.8 inch `2432S028R`. This board has the same screen wiring, but another light pin and another touch wiring.

- **Light:** OverSeer keeps it on at full brightness while an app runs, so the picture is visible. An app cannot dim the screen.
- **Touch:** works only in apps built for the `2432S024R`. The board name is usually in the file name, and Get apps shows it. In other apps touch does nothing, or the app reads a constant touch in one corner. The launcher cannot repair that, because the wiring is fixed inside the app.
- **Builds for this board:** the list names only the 2.8 inch file for Bruce, Launcher, Marauder, Tactility and UniGeek, but their projects also publish one for this board. OverSeer downloads that one instead. The file names are in `catalog/apps.json` (`swap`).
- **Picks (`url` and `author`):** on the `ESP32-2432S024R`, **Picks** is the first and default order of **Get apps**. It lists entries in `catalog/apps.json` with a direct `url` first (single version `latest`, no date or file size), then entries with `swap` from LauncherHub, sorted by name. Other boards do not show **Picks**.
- **Turned pictures:** the installer corrects one known mistake and can turn apps by 180 degrees, see the [manual](USER_MANUAL.md#apps-on-their-side-or-upside-down). It changes a few bytes and writes the checksum and hash of the image new. Signed apps stay as they are.
- **Touch calibration:** some apps have their own, for example **Calibrate Touch** in Launcher. It is kept with the settings of the app.
- **Colors:** files with `inverted` or `2USB` in the name can show wrong colors.
- **Crashes:** after five starts, each within about 20 seconds of the one before, the bootloader goes back to the launcher (bootloader version 4).

18 apps from the list were started on the board for 18 seconds each, and none crashed. Security test tools were not started.

To add or change a description, edit `catalog/apps.json` and run `python scripts/build_web_page.py`.
