# Changelog

## [Unreleased]
### Added
- **Boards without a screen:** two new builds for a plain ESP32 with 4 MB and an ESP32-S3 with 16 MB of flash. The web installer sets up Wi-Fi and PIN over the USB cable, then the web page does the rest. Every setting that needs a finger on the screen elsewhere has a command over USB. `headless` was tried on one board, `headless_s3` on none. See [Boards without a screen](HEADLESS.md).
- **Access from outside with WireGuard, off by default:** the board joins your private network by itself, without a computer at home and without an open router port. **Wi-Fi > Access from outside** on the web page. Tested with a peer written for the test, not with a real server. See [Remote access](REMOTE_ACCESS.md#tunnel-in-the-board).
- **Access from outside over a relay, off by default:** the board calls a relay of your own, and any browser reaches its whole web page there, without a router setting and without WireGuard. Board and browser encrypt everything with a key that the relay never gets. **Wi-Fi > Relay** on the web page, `relay` over USB. Tested on one `ESP32-2432S024R` with the relay in the same network. See [Remote access](REMOTE_ACCESS.md#relay).
- **From one board to another:** **Settings > Other board** sends files to another OverSeer board, and shows and controls its screen. At home, or through the tunnel. The certificate of the other board is compared before the PIN is sent. Tested with a computer in the place of the other board. See [Remote access](REMOTE_ACCESS.md#from-one-board-to-another).
- **One screen on the web page:** the **Screen** tab shows OverSeer, and the app while one runs with the monitor over USB. Before, these were two pictures below each other. New there: **Full screen** and **Save picture**. Tested in a browser with a pretended board.
- **Update files for each kind of board:** a release can hold files for the ESP32-S3 and for boards without a screen. Older launchers ignore them. No release has them yet.
- **Search beyond GitHub:** the **Search** tab also looks on GitLab, the Internet Archive and npm, and takes the `https://` address of any file. Tried in a browser against the real sites.
- **Files over USB:** the page **Files** of the web installer sends files to the SD card, saves, renames, moves and deletes them, and makes folders. No Wi-Fi is needed. A board with a screen asks first. See the [manual](USER_MANUAL.md#files-over-usb).
- **Find files at the board:** **Settings > Apps > Find files**, or the button under **Get apps > Search**. It searches projects on GitHub, shows their files by kind (apps, web pages, infrared, pictures and more) and saves one of them, or the whole project as `.zip`. The address of a project or of any file works, too.
- **Whole projects on the web page:** paste the address of a GitHub project under **Search** to see its files, or save all of it as `.zip`.
- **Themes on the web page:** **Settings > Colors > Theme** offers the four themes of the board.

### Changed
- **A smaller launcher:** three programs that OverSeer adds to large apps, for the monitor and for live screens over Wi-Fi are now in a file on the SD card, 27 KB. The board loads it by itself when it has Wi-Fi, or the web installer sends it over USB. The launcher knows its SHA-256 and uses no other file.
- **Own colors reach the board:** colors chosen on the web page now apply to all screens, not only to the web page. Text, buttons and edges are made readable if the chosen colors are too close to each other.
- **Messages no longer cover buttons:** at the board they show in place of the title, so the button that says **Tap again** stays in view.
- **Easier to see and tap:** buttons, rows and fields at the board have edges with a contrast of 3:1 or more, disabled buttons look the same everywhere, and the keyboard follows the theme. On the web page and the installer, controls are at least 44 pixels high.
- **Web page:** all tabs fit on a phone, and the arrow keys change tabs.
- **One way of writing:** all texts of the board, the web page, the installer and the documents start with a capital and go on in lower case. Codes such as `PENDING_VERIFY` show as words; the logs keep them.

### Fixed
- **Uploads on the web page:** when the board refused a file, the page said that the connection broke. Now it asks the board first and shows the reason, for example a full card or **Unsigned apps** being off. An upload to the SD card is tried a second time if the connection really breaks.
- **The web page can no longer cut its own connection.** The board refuses changes to the way you use: its Wi-Fi, the hotspot, WireGuard or the relay. Over the hotspot you can still change the Wi-Fi. Web access off, safe mode, and lock or restart with the secrets vault on are only at the board. The same goes for these buttons on the live screen. A changed private address is used from the next restart on.
- **BOOT controls every screen:** also on boards with touch, so Recovery works with a broken touch panel. Hold BOOT for one second to get the frame, then: short = next, hold and let go = press, hold longer = back. The touch calibration now needs 8 seconds instead of 3.
- **Start menu:** BOOT while the eye shows offers OverSeer, the installed app or Recovery.
- **Settings in six groups:** instead of two long lists with up to nine pages. **Advanced** is gone, its rows are in the groups. Relay and WireGuard can be switched on and off at the board.
- **Accessibility:** large text together with large buttons, high contrast, messages that stay longer, steady touch for hands that shake, control with BOOT.
- **Options for one app:** pin it to the top of **My apps**, and allow or block Wi-Fi and Bluetooth for this app only.
- **Self-test** and **First setup** are new. Recovery and safe mode no longer start the hotspot.
- **Terminate connection:** a red button under **Wi-Fi > Connection** on the web page cuts the way you use on purpose, after a confirmation that says how to get back in. It also signs everybody out.
- **Tapping the live screen on an iPhone:** the zoom, the magnifier and the text selection of Safari can no longer take a touch away. **Full screen** is hidden where the browser does not have it. Tested with the engine of Safari on a PC, not on an iPhone yet.
- **Quicker answers of the web page:** the board waited for a receipt between the two parts of an answer.
- Long names in text fields at the board showed their end instead of their start.
- With large buttons, the second line of rows touched the edge.

## [2.5.0] — 2026-12-24 OverSeer
### Added
- **Touch in the browser for running apps, off by default:** with **Settings > Advanced > Apps: Touch** (web page: **Settings > Apps > Touch in the browser**), apps that you install from then on can be used from the picture: tap, hold and drag, over USB and over Wi-Fi. The app needs no change: the monitor answers in place of the touch chip. Only on the `ESP32-2432S024R`. A test program on the board read 600 of 600 positions right; not tried with a finished app yet. See [Known issues](KNOWN_ISSUES.md) for apps where it cannot work.
- **Web installer:** `site/` installs OverSeer over USB from Chrome or Edge, with a backup first, and shows features, apps, a board to try and the manual. It reads the chip and takes the right file by itself. Tested in a browser with a simulated board, **not with a real one yet**. See [Building](BUILD_INSTRUCTIONS.md#web-installer).
- **One firmware for all boards with the same chip:** the launcher finds the touch chip and the panel at the start and sets itself up. Eight ESP32 boards share one file, two ESP32-S3 boards another. If the panel does not say what it is, you choose the right picture once. Tested on the `ESP32-2432S024R`: install over USB, the choice of the picture, corner calibration and restarts. **Not tested on the other boards.** See [Hardware compatibility](HARDWARE_COMPATIBILITY.md).
- **Control without touch:** if there is no touch chip, a frame shows what is selected. **BOOT** pressed shortly goes on, held it presses. On the T-Deck the keyboard and trackball work. **Not tested on a board yet**.
- **Secrets vault, off by default:** **Settings > Advanced > Secrets vault** encrypts saved Wi-Fi networks, the hotspot, the web PIN, the GitHub token and the keys of the board with a passphrase. OverSeer asks for it at each start. **Skip** goes on without Wi-Fi and web page. Turning it on erases the old unencrypted copies and offers to delete saved app settings on the SD card. Before an app starts, the secrets in memory are overwritten. If the dead man's switch runs out while the vault is locked and the clock is not set, the board locks and does not erase. The board suggests a passphrase of six random words. **Lock now** and an automatic lock close the vault again. An older launcher that does not know the vault is refused, or started only after a warning at the board. Checked on the PC. Tested on the `ESP32-2432S024R`: turning it on and off, a restart, a wrong and the right passphrase. Limits: [Security model](SECURITY_MODEL.md#secrets-vault).
- **`scripts/check_board.py`:** compares the launcher on a board with the official release over USB, and searches its flash for texts such as a test password. Tried with one board.
- **Search:** a new tab of the web page finds apps, web pages, infrared codes, pictures, fonts, sounds, scripts, data and other files on GitHub, in the app list and on the SD card. It ranks with BM25, the method of common search engines, finds similar words and forgives typing errors. `ext:html` limits the ending, `-word` leaves something out. **To the SD card** lets the board download the file: apps to `/firmware`, everything else to `/downloads`. Tried in a browser against GitHub and a stand-in for the board, not on a board yet.
- **App monitor, off by default:** with **Settings > Advanced > Apps: Monitor** (web page: **Settings > Apps > Monitor in new apps**), the installer adds a small program to each new app. It runs above everything in the app, shows the app's screen over the USB cable, and ends the app when **BOOT** is held for 4 seconds, also when RESET stays in the app. No app needs a change. Tried with a few apps on one board. Only on the `ESP32-2432S024R`. Limits: [Known issues](KNOWN_ISSUES.md).
- **Screen of an app over Wi-Fi, off by default:** with **Apps: Monitor** on **USB+Wi-Fi**, the installer also looks for the network functions in the app and, only if all of them are found and fit together, adds a module that sends the picture over the app's own Wi-Fi. Works with many apps made with Arduino-ESP32 2.0.11 to 2.0.17. The picture and the commands are encrypted with a key that is new for each install. Tried with a few apps on one board, the encryption with a test app there. Not tried over a home Wi-Fi or for hours.
- **Start shows the app:** if the app has the monitor and the board is on the USB cable, **Start** on the web page opens the **Screen** tab with the picture of the app. It comes back by itself when the app restarts. For an app without the monitor, the page says how to get the picture.
- **Three ways to watch an app:** the **Screen** tab, the file `tools/app_screen.html` (both need a browser with Web Serial), and `scripts/app_screen.py`, which shows the picture in any browser, with `--lan` also on other devices.
- **Display boost:** at each start the display finds its fastest safe speed. The refresh rate goes to the fastest value of the data sheet and is then measured: 136 instead of 115 pictures a second on the `ESP32-2432S024R`. The bus to the display is tested at 80 instead of 40 MHz: noise is sent and read back, and one wrong pixel means 40 MHz. The tested board loses pixels at 80 MHz, so it stays at 40; other panels may do better. If 80 MHz passes, it is checked again at each start and while the board runs. After a crash everything runs at the standard speed. **Settings > Advanced > Display boost** switches it off, **System info** shows the result. Installed apps set up the display themselves and are not affected.
- **Lock screen:** **Settings > Lock screen > Lock when dark** locks the screen when the display goes dark. The web page keeps working and can unlock the screen with the code. The lock stays after RESET. A short press of **BOOT** switches the display off, so it is also the quick way to lock. The lock screen shows the time if the clock is set.
- **Light switch for apps:** **Settings > Advanced > Apps: LED light**, also on the web page. **Blocked** keeps the coloured light on the back off, whatever the app does. It needs no new install of the app. See [Known issues](KNOWN_ISSUES.md) for the limits.
- **Back to OverSeer on the web page:** while an app runs, the panel offers a way back **Over Wi-Fi** for apps built with OverSeer Link, and **Over the USB cable** for every app, if the board is plugged into the computer and the browser has Web Serial (Chrome, Edge).
- **Vault on the web page:** **System** shows whether the vault is on and when it locks. **Lock the vault** locks it with a restart. Turning it on and off stays at the board. Not tested on a board yet.
- **Which build runs:** **System info**, the web page and the log show the commit that the launcher was built from. A `+` means that files were changed since.
- **Bootloader in the release files:** `scripts/check_board.py` compares the board with it.
- **Encrypted files on the SD card:** with the secrets vault on, **Files** has **Encrypt** and **Decrypt** for single files, at the board and on the web page. Saved app data is encrypted by itself. **Secrets vault > Key for files** shows a code to write down. With it `scripts/open_files.py` opens the files on a PC, and another board can take over the key. File names, folders and what apps write themselves stay readable. Limits: [Security model](SECURITY_MODEL.md#encrypted-files-on-the-sd-card).
- **Backup of all settings on the SD card:** **Settings > Advanced > Save/restore cfg > Back up all to SD card** saves the settings with Wi-Fi networks, keys, the lock and the vault in one encrypted file. A code on paper opens it, also on another board. The old **Save** and **Restore** are now **Quick save** and **Quick restore**.
- **Format SD card** in **Settings > Advanced**, only at the board and with a second tap.
- **Crash report:** after a crash OverSeer shows a note on Home. **Settings > Advanced > Last crash** says what happened and where, and the card gets a list in `/overseer/crash.txt`. The report is also in the diagnostics file of the web page.
- **Recovery while the eye shows:** press **BOOT** during the start animation. Before, BOOT only skipped it, and the way in the manual started the chip's USB download mode.

### Changed
- **Faster picture of apps over Wi-Fi:** about a quarter more on the `ESP32-2432S024R`, measured with a test app. A small moving part comes about 13 instead of 10 times a second, a full picture of coloured areas 2.4 instead of 1.8 times. The display is read at 26.7 instead of 20 MHz if a check finds no difference, and the module in the app packs the rows. An app that works hard on core 0 gets less time there while somebody watches; core 1 is not affected. Apps need a new install for this.
- **Wrong PINs count for each device:** somebody who guesses no longer locks you out at once. After 20 wrong PINs from all devices together everybody waits. Not tested on a board yet.
- **Forgotten passwords are overwritten**, also without the vault: after you forget a network, or change the token, the PIN or the hotspot password, the next start removes what is left in flash. Not tested on a board yet.
- **`scripts/check_board.py`** no longer calls a genuine bootloader of another build wrong. It says that it cannot tell.
- **The owner's code is asked once:** at the screen it then counts for five minutes from the last use, and ends when the display goes dark or the board locks. On the web page, checking in asks once per sign-in. **Erase now**, **Remove code** and unlocking always ask.
- **The web page asks for the PIN less often:** an open page stays signed in for up to 8 hours instead of 30 minutes, and it stays signed in when you start an app or restart the board from it.
- **Smaller launcher:** about 95 KB less on the `ESP32-2432S024R`. The fonts hold only the symbols that OverSeer shows, and drawing code for round corners, shadows and pictures is left out. The targets of the touch calibration and the scroll bars are now square. The code for decimal numbers is replaced by a small one for the whole numbers that OverSeer needs, and all fonts share one kerning table.
- **Less work in the background:** a timer that woke the processor 500 times a second is gone, the touch chip is asked less often, and files on the SD card are read in blocks of 4 KB instead of 128 bytes: 1 MB took 0.76 s instead of 1.5 s on the `ESP32-2432S024R`.
- **Flash is erased in blocks of 64 KB** when an update moves to its place and when app data or the rest of a large app is written, instead of 16 times 4 KB: 256 KB took 1.25 s instead of 3.5 s on the `ESP32-2432S024R`.
- **Erase whole SD card** (self-destruct) checks that the card is empty and works afterwards. If not, it tries once more and then says so.

### Fixed
- **The secrets vault could not be turned on** on any board: the random generator got too little to start with. Found on the `ESP32-2432S024R`.
- **Settings that cannot be read were erased without a word**, the vault and the lock code too. The board now starts in **Recovery**, and only **Erase settings** there deletes them.
- **An automatic launcher copy replaced another launcher** with the same version number, for example a test build. It now gets its own name, such as `launcher-2.5.0-2-b250.bin`. After nine copies there is no new one.
- **Go on** for an older launcher without the vault stayed allowed until the next restart if that launcher did not start.
- The vault said `Not enough memory` while another job was still running.
- Any device in the network could stop the Wi-Fi picture of an app for a second or more. Apps need a new install for this.
- **An app could hang and restart** while its picture went out over Wi-Fi and the app did much at the same time. Tried under load on one board. Apps need a new install for this.
- The launcher could not be built for the boards with an ESP32-S3.
- **Restoring a launcher copy** lost the data of the installed app. If that app had its own space plan, the restored launcher could also fail to start.
- The web page asked for the PIN again after each download or internet request that needed the memory of the web server.
- Settings backup, key files and copied files: if the last bytes could not be written, the good file was replaced by a broken one.
- An automatic launcher copy that failed at its end left a file open.
- The web page got `200 OK` instead of `409 Conflict` for one refused request.
- **The SD card was missing after a crash or RESET** if it was just being written, until the power was cut. OverSeer now wakes it up.
- **A card whose formatting was cut off** showed hundreds of folders with unreadable names. They are hidden now, and the log says that the card must be formatted again.
- **The web page waited only 20 seconds** for a file to be deleted and then showed an old list.

## [2.4.0] — 2026-12-23 OverSeer
### Added
- **The installed app survives a launcher update:** the update needs the app's space. OverSeer now makes sure that the app is on the SD card first, writes a copy if there is none, and installs it again with its data after the update. **Update ready** and the web page say what happens. Without an SD card they warn that the app will be removed. If the copy cannot be written, the update stops before it changes anything. The same applies to restoring a launcher copy.
- **Build tool for OverSeer Link:** `python scripts/link_app.py <folder or owner/repo>` builds an open-source app with the live screen, without changing its files. It checks chip, display library and size, and takes display pins and touch limits from the code if it can read them. See [Live screen for apps](APP_LINK.md).

### Fixed
- The log showed `Unexpected txn transition COMMITTED -> HEALTH_CHECK` after every launcher update, although nothing was wrong.

## [2.3.1] — 2026-12-23 OverSeer
### Changed
- **Launcher updates without a key:** if no key is approved, the board no longer stops with `No trusted key`. It shows a warning, and **Install anyway** installs the update. Board type, size and checksum are still checked. This works only at the board, not from the web page. With an approved key, only a valid signature installs, as before. An update from 2.2.0 to 2.3.0 over Wi-Fi without a key was tested on the `ESP32-2432S024R`.

## [2.3.0] — 2026-12-23 OverSeer
### Added
- **Lock:** **System > Lock this board** on the web page, or **Settings > Advanced > Lock, self-destruct** at the screen. A locked board shows only the lock screen, starts no app, and stays locked after RESET and power cuts until the owner's code is entered at the board or on the web page. **Lock at every start** is a switch.
- **Self-destruct, two new choices:** the dead man's switch can **lock** instead of erase, and **Disable after erase** also removes the launcher, so the board starts again only after a USB flash.
- **Live screen:** the new **Screen** tab of the web page shows OverSeer's screen and lets you use it with mouse and keyboard. Only what changed is sent. **Settings > Advanced > Web: Live screen** at the board sets it to Control, View or Off. It does not show running apps.
- **OverSeer Link:** a library for apps you build yourself. It shows the screen of the running app in the browser and takes mouse input, without a change in the app's code. For TFT_eSPI and Arduino_GFX, see [Live screen for apps](APP_LINK.md).
- Tested on the `ESP32-2432S024R`: the lock over RESET, **Lock at every start**, the live screen, and OverSeer Link with both display libraries. Not tested on a board: **Disable after erase**, and the dead man's switch that locks.

### Changed
- The button **Lock** at the top of the web page is now called **Sign out**.

### Fixed
- Web page: **Start** did nothing for up to 3 s after opening the page on another tab.

## [2.2.0] — 2026-12-23 OverSeer
### Added
- **Downloads in the background:** **Download** at an app puts it on a list of up to 8 and you go on using OverSeer. The top line shows the progress; tap it for the list, with cancel, try again and clear. Opening an app list or installing an app pauses the download, and it goes on where it stopped. The web page has the list too. It is offline while downloads run, and they start 10 s after the last one you add there.
- Boards with much more free memory download two apps at once. The `ESP32-2432S024R` has memory for one secure connection, so it takes them one after the other. Two at once are not tested on hardware.
- **Downloads survive a restart:** the list is on the SD card, and a half file goes on where it stopped if the server still has the same one. You can start an app or install one at any time; the downloads wait and go on later.
- **Updates for all apps on the card:** OverSeer looks about once a day for newer versions of the apps in `/firmware` that came from **Get apps**. **My apps** marks them, and one button downloads all updates. The web page shows them too.
- **Start animation:** the eye now plays only after power-on, after RESET and at the first start. A return from an app or a restart goes straight on, about 3 s faster. **Settings > Advanced > Start animation** switches it off everywhere.
- **Radio switches for apps:** **Settings > Advanced > Apps: Wi-Fi** and **Apps: Bluetooth**, also on the web page. If blocked, OverSeer changes the settings with which newly installed unsigned apps start that radio, so the start fails. **Manage app** shows what an app has and what is blocked. Only on the `ESP32-2432S024R`. Limits are in `KNOWN_ISSUES.md`.
- **Self-destruct can erase the whole SD card:** a switch, off by default, for files that other apps leave on the card.
- **Idle eye:** **Settings > Advanced > Idle screen** shows a dim eye that looks around instead of a dark screen when the display sleeps.
- **App switcher:** apps you install from the internet or the web page also stay on the SD card, in `/firmware`. The play button in **My apps** switches to another one in about 10 to 20 seconds, with its data, settings and update information. Switch it off at **Settings > App space** or on the web page.
- **Upright picture:** **Settings > Display > Upright** turns OverSeer to 240x320. Every screen has a layout for it, lists show one row more, and the touch calibration stays valid.
- **Picks:** the first list in **Get apps** on the `ESP32-2432S024R`, on the screen and on the web page. It holds only apps with a build for this board: SquachWatch, CYD Guard and H@N Game Boy straight from their projects, and five from LauncherHub.
- **Apps from any `https://` address in the list:** entries in `catalog/apps.json` can name a file directly (`url`, `author`).

### Fixed
- **Broken downloads:** the memory got split up until the buffer of the secure connection did not fit any more, and the download had to connect again. That buffer now stays reserved.
- **Self-destruct left apps on the SD card:** it erased only `/overseer`. Now `/firmware` and `/launcher` go too, app data and lists are overwritten before they are deleted, and background jobs stop first.
- **Standing downloads:** a connection without data for 20 s is ended, and the download goes on from there. Before, it could stand still for almost a minute.
- **Cancel** stops a download at once. Before, the rest of the file was still read.
- **Tactility 0.7:** touch works. The picture was upside down compared to the touch panel, and the app had no calibration. OverSeer now turns it and writes your touch calibration into its settings during the install.
- Long names in setting rows get the space that a short value leaves.
- **Faster Wi-Fi join:** OverSeer remembers the channel of your network and listens there first. On the test board it is online 4 to 5 s after the start, about 3 s earlier than before, if the router accepts it at once. It also signs off from the router before a restart.
- **Web PIN lock:** a restart no longer ends the wait after wrong PINs. A new PIN at the screen still does.
- **Large apps:** the loader's screen is upright too when OverSeer is.
- **Low memory:** a running download, the web page and the launcher backup give their memory back before an install, and the web page goes off for a moment if a request to the internet needs its memory. The backup goes on when nothing else runs.

### Changed
- **More free memory:** about 16 KB less for the screens, which never used it, and 3.5 KB less for each open file on the SD card.
- **Faster SD card:** up to 20 MHz instead of 4 MHz. OverSeer checks the card at the start and goes down to 10 or 4 MHz if a read fails.
- **Get apps:** arrows beside the version choose another one, and its position shows, such as `(1/5)`. **More** opens a page with the full description, author, size, file name and project page.
- Apps without a version date show **Reinstall** instead of an update.
- **Smaller launcher:** 93 KB less, mostly the texts of ESP-IDF's own serial messages. OverSeer's log is complete. To get the others back, change `CONFIG_LOG_DEFAULT_LEVEL_NONE` in `firmware/configs/sdkconfig.defaults`.

## [2.1.1] — 2026-12-22 OverSeer
### Changed
- **Update source:** a board without a repository uses this one. It still installs only releases signed with a key you approved at the screen.
- **New name:** RL Phantom 2.4 is now OverSeer, a general app launcher. Older builds still count as a launcher for updates.
- **Smoother screen:** drawing runs on its own CPU core above all background jobs, with two buffers and background transfers. On the board a screen change takes about 90 ms instead of 150 ms, the boot eye runs at 46 instead of 22 frames per second, and a launcher backup no longer freezes the screen (longest pause 18 ms instead of 410 ms). Costs about 14 KB of flash and 5 KB of RAM.
- **Faster code:** OverSeer reads its own code from flash at QIO 80 MHz instead of DIO 40 MHz, and LVGL is built for speed. It checks the faster mode at every start, falls back if a read is wrong, and stays at the standard speed after a crash. The bootloader and installed apps keep the standard speed. A screen change takes about 65 ms.
- **New web page:** a login screen, one install form with drag and drop, a readable status, and questions before risky actions. Errors and progress are clear, and the page tells you when the board is offline. It is stored compressed (12 KB instead of 24 KB) and a Content-Security-Policy blocks foreign scripts.
- **Square corners** on all buttons, lists and fields, so they match the text accents.
- **ASCII look:** the boot eye is drawn with text characters (code 3.8 KB before, 1.3 KB now), with matching progress bars, panel corners and title marks.
- **New screens:** Home, My apps, Get apps, Files, Settings. Wipe device now also removes the installed app and its data.
- **Flash layout:** launcher 1344 KB, app space 2624 KB, launcher files 64 KB (`seerfs`). The core dump partition is gone. Boards move over once with `scripts/migrate_layout.py`.
- **Bootloader version 5** restores a damaged partition table (since 3), stops apps that keep crashing (since 4), and knows the RESET setting (since 5). It must be flashed once over USB.
- **Smaller firmware:** unused network and TLS features and the module manager were removed.

### Added
- **Hotspot settings:** own name and password, a new random password, and a hidden name, on the screen and the web page. The default name no longer has a part of the hardware address in it.
- **Privacy:** a made-up hardware address for each Wi-Fi network, no device name for the router, no calls for saved networks by name, clock traffic that can be switched off, logs without network names and addresses, and a button that clears them. Details in `docs/PRIVACY.md`.
- **More boards:** nine more build targets, two of them with the ESP32-S3 and 16 MB flash. Not tested on hardware.
- **Screen colors:** for panels that show inverted colors or red and blue changed over.
- **Remove key:** deletes and refuses the trusted signing key, at the screen.
- **Longer web PIN:** 6 to 12 digits. The lock after wrong PINs gets longer each time.
- **Remote access:** `scripts/remote_access.py` on a computer at home makes the web page reachable through a private network. It checks the certificate of the board.
- **Running app on the web page:** after Start the page says how to come back, links to the web page of the app, and connects again by itself.
- **Self-destruct:** erases the board from the web page or the screen, with a code. Optional: a dead man's switch, and a red herring screen that shows an update meanwhile. Off by default, set up only at the screen.
- **RESET button setting:** RESET can bring back OverSeer (default) or stay in the app. Needs bootloader version 5.
- **Display fixes for installed apps:** a cropped, sideways picture (Tactility) is corrected during the install. Any app that sets up the ILI9341 in a common way can be turned by 180 degrees.
- **Large apps:** an app that does not fit next to the launcher can use the launcher's space too, up to 3884 KB with its data instead of 2624 KB. While it runs, OverSeer waits on the SD card. RESET brings it back. Each switch takes about 12 seconds. Apps that fit work as before.
- **Manage app:** version, update check, other versions, data and removal of the installed app, on the screen and the web page.
- **Own settings for each app:** an app gets its own NVS partition. It can no longer fill or erase the launcher's settings by accident, and its settings survive an update.
- **Builds for this board:** for Bruce, Launcher, Marauder, Tactility and UniGeek, Get apps downloads the file made for the 2432S024R, so touch works.
- **ASCII eye on the web page:** a big one on the sign-in page that follows the mouse or finger and blinks, a tiny one in the title bar after that, and a matching page icon. They stand still when the device asks for less motion. Idea from [asciieye](https://github.com/excepterr/asciieye).
- **App descriptions:** Get apps shows what each app does, who made it, and whether the file is made for this board. The web page has the same list with search. Descriptions are in `catalog/apps.json`, because LauncherHub has none.
- **Crash guard:** after five starts within seconds the bootloader goes back to the launcher, which says so. Needs bootloader version 4.
- Online app list (LauncherHub), install from an `https://` address, and direct install from the browser.
- App data partitions with files, and saving, restoring, clearing and resizing app data. Old data goes to the SD card before an app is replaced.
- File manager for the SD card on the screen and in the browser, and an NVS editor for apps in the browser.
- Hotspot, autostart, and screen sleep.
- **Clock:** time in the title bar, and a clock screen with ASCII digits, 23 time zones with summer time, and 12 or 24 hours. The time comes from `pool.ntp.org` when Wi-Fi connects.

### Fixed
- The settings backup no longer keeps Wi-Fi passwords, and old backups are cleaned at the next start.
- A saved network is found again when it is not the last one that was added.
- A reset or a restored copy of the settings could leave the picture turned the wrong way, or upright, for which there are no screens. The rotation is now applied at once, only the two wide positions are accepted, and a reset keeps the touch calibration.
- Downloads on a weak link gave up after five breaks in total. Now they give up only when nothing arrives any more.
- Opening another list while the app list was loading showed the wrong result.
- The LCD now gets its voltage, gamma and refresh settings (100 Hz). It ran on chip defaults before, a likely cause of faint flicker.
- Screen flicker while Wi-Fi is on: the radio stays awake, and status labels redraw only when they change.
- The board gave up on Wi-Fi after about 30 seconds without the router, or after a scan while joining, until the next restart. It now keeps trying, at most 30 seconds apart (60 with the hotspot on).
- Black screen in apps for the 2.8 inch board: they switch another light pin. The light now stays on, at full brightness, while an app runs.
- Apps without rollback support went back to the launcher after their first own restart. With bootloader version 4 they stay.
- Two tasks could stop the web server together and use freed memory.
- Overlapping text on the Change data size screen.

## [2.0.0] — 2026-12-22 (Home layout, bigger apps & SD launcher backup)
### Added / changed
- **Home layout partition table (`partitions/partitions_launcher_4mb.csv`, `platformio.ini`):** Moved backup launcher storage to SD (`/launcher`) so `ota_0` is 1408 KB (`0x160000`, launcher home slot), `ota_1` is 2432 KB (`0x260000`, app & staging slot), `storage` is 128 KB (`0x3D0000`), and `coredump` is 64 KB (`0x3F0000`). Firmware detects the layout at run time and keeps legacy equal-size `partitions_dual_ota_4mb.csv` behavior unchanged. Moving an existing board requires USB once (`scripts/migrate_layout.py`).
- **Move-home update flow (`update_manager.h/.c`, `github_manager.c`, `sd_firmware.c`, `main.c`):** Added `home_layout`, `max_launcher_bytes`, `max_app_bytes`, `running_in_ota1`, `move_home_attempts`, `move_home_needed`, `RLP_FLASH_OP_MOVE_HOME`, and `rlp_update_move_home()`. Stages updates and apps only into `ota_1`, refuses staging/starting apps while running in `ota_1` (`Update not finished`, with a retry button in STORAGE MAP), checks launcher updates against `max_launcher_bytes`, and moves a healthy image from `ota_1` to `ota_0` with dual SHA-256 verification and a 3-attempt NVS limit before switching `otadata`. Never erases `ota_0` while `pending_verify` is set.
- **SD launcher backup (`launcher_backup_logic.h/.c`, `launcher_backup.h/.c`, `tests/test_launcher_backup_logic.c`):** Added pure logic module (no ESP-IDF includes) for filename building/exact matching, home-layout and move-home decisions, and length-checked record encode/decode. Added low-priority post-UI backup task copying `ota_0` to `/sdcard/launcher/*.part` with SHA-256 read-back verification, NVS `rlp_bkp` records for the 2 newest backups (older files this board recorded are deleted), fast cancel (1 s wait on app run), and restore verifying flash read-back SHA-256 against NVS (`Backup changed on the card`).
- **UI refresh (`app_ui.h/.c`, `configuration_manager.h/.c`):** Paged `APPS` (4 rows Standard / 3 Big, no vertical scroll, fixed bottom bar, letter squares, state chips, sorted with installed first, full-body install/restore card), `HOME` full-width `Run <name>` strip using NVS-remembered app filename (`rlp_sec/last_app`), `STORAGE MAP` flash-usage bar + SD backup restore + collapsible `Details`, `RECOVERY` `Restore launcher from SD` button, and full-screen `Finishing update` progress view during move home.
- **Review fixes:** The background backup holds no flash-operation claim and yields to installs and updates. The attempt counter is cleared only after `ota_0` passes its health check. A launcher file larger than the home slot is refused. A backup that changed on the card is forgotten and written again at the next start. Launcher size budget is 95% of `ota_0` (now 92.3%).
- **Tested on hardware:** migration with `scripts/migrate_layout.py`, SD backup, changed backup refused, restore, resets at 5%, 40% and 90% of the copy, the 3-attempt limit with retry, and an app started from the 2432 KB slot with RESET back to the launcher.
- **Scripts, tests & docs:** Updated `generate_manifest.py`, `sign_release.py` (added `--app` for `0x260000`), `release.py`, `ota_drill.py`, `host_tests.py` (new partition checks + move-home/restore/prune invariants), `.github/workflows/ci.yml`, and documentation.

## [2.0.0] — 2026-12-22 (Apps launcher & full-flash SD images)
### Added / changed
- **Full-flash & plain app locator (`sd_firmware_logic.h/.c`, `tests/test_sd_firmware_logic.c`):** Added `rlp_sd_fw_locate_app()` supporting plain app `.bin` files and full-flash dumps with a partition table at `0x8000` (`factory`, else `ota_0`, else lowest-offset app), real image length calculation with overflow/bounds guards, `elf_sha256` extraction, `rlp_sd_fw_same_build()`, non-blank data FS detection (`0x81`/`0x82`/`0x83`), distinct ASCII error codes/strings, and unit tests. Increased `RLP_SD_FW_MAX_FILES` to `24`.
- **Installer & start-after (`sd_firmware.h/.c`):** Populated `app_size`, `full_flash`, `has_data_fs`, `too_big`, `installed`, and `loc_err` on scanned entries. Installer copies exact `app_size` bytes from `app_offset`, verifies readback hash/`.sig` over the extracted app, and supports `start_after` (calling `rlp_update_start_other_slot()` after releasing `RLP_FLASH_OP_SD_INSTALL`).
- **Bootloader return guard (`update_manager.h/.c`):** Checked `esp_ota_get_bootloader_description(NULL, ...)` once at init and exposed `return_supported` in `rlp_ota_status_t`. `rlp_update_start_other_slot()` returns `ESP_ERR_NOT_SUPPORTED` for non-launcher apps on bootloaders older than version 2.
- **APPS view & 3x3 Home (`app_ui.h/.c`):** Added `RLP_VIEW_APPS` as the first Home tile (`3x3` Standard, 3-page `2x2` Big), 6 rows per page with Prev/Next, Rescan, empty states, two-tap `Run` (direct start if installed, install+start otherwise), data-FS warning, bootloader warning (`Needs USB bootloader update`), and shared progress/Cancel tick handling. Moved the file list out of `RLP_VIEW_SLOTS` and added `Open Apps`.
- **Web upload & invariants (`web_server.c`, `scripts/host_tests.py`, docs):** Raised `h_sd_upload` limit to 16 MB and updated UI text to point to `APPS`. Added host invariants for `app_offset`/`app_size`, bootloader guard, `CONFIG_BOOTLOADER_PROJECT_VER=2`, and unused-sector otadata hook. Updated `APPS_AND_SLOTS.md` and `USER_MANUAL.md` with USB bootloader, RESET return, board/1792 KB limits, shared NVS/storage, uncopied data partitions, and third-party Wi-Fi/settings risk.

## [2.0.0] — 2026-12-22 (Storage & slot manager)
### Added
- **Apps from SD card, hardening:** A slot is marked unchecked in NVS while it is written and is erased at the next start if power failed before the signature check (GitHub updates use the same guard; failed updates now erase the slot). `Rollback` only returns to a launcher, never to another app. The Web UI can upload `.bin` / `.bin.sig` files to `/firmware` on the SD card but cannot install them.
- **SD Firmware Installer (`sd_firmware_logic.h/.c`, `sd_firmware.h/.c`, `sdkconfig.defaults`, `CMakeLists.txt`):** Enabled FATFS heap long filenames (`CONFIG_FATFS_LFN_HEAP=y`, `CONFIG_FATFS_MAX_LFN=96`). Added pure C name filter (`.bin` case-insensitive, skips `.` prefix, `/`, `\`, control chars, and names >63 B), bounded ESP32 image/app-descriptor header parser (`0xE9`, chip `0x0000`, descriptor `0xABCD5432`), and install decision logic. Added dedicated 8 KB install task that reads `.sig` (<=128 B) into RAM first, writes `.bin` in 4 KB chunks to the inactive slot, hashes bytes read back from flash, verifies ECDSA over that digest, refuses any bad `.sig` even when unsigned apps are allowed, erases the inactive slot's first sector on refusal/cancel after writing begins, never switches the boot slot, and logs one line via shared `rlp_update_record_history()`.
- **Slot Controls & Mutual Exclusion (`update_manager.h/.c`, `github_manager.c`, `system_manager.c`, `configuration_manager.h/.c`):** Added `active_name`, `alt_name`, and `alt_used_bytes` to `rlp_ota_status_t`, `rlp_update_stage_read()`, `rlp_update_stage_finish_no_switch()`, `rlp_update_invalidate_alt_slot()`, `rlp_update_start_other_slot()` (sharing switch logic with rollback), and shared `rlp_update_record_history()`. Added spinlock-backed `rlp_update_claim_op()`/`release_op()` preventing races between GitHub OTA, SD install, and device wipe. Added `rlp_sec/sd_unsign` (`rlp_sec_*_allow_unsigned_apps()`, default OFF, cleared by **Defaults**).
- **LCD Slots View & Read-Only Web Status (`app_ui.h/.c`, `web_server.c`):** Added **`Slots & Apps`** button in **STORAGE** and scrollable `RLP_VIEW_SLOTS` (Standard & Big modes) with slot cards, two-tap **`Start`**, SD free/total MB + **`Rescan`**, two-tap **`Unsigned apps: OFF/ON`**, up to 12 `.bin` files (`SIGNED?`/`UNSIGNED`, two-tap **`Install`**, disabled while unsigned is off), progress bar + **`Cancel`**, and view-only **Partitions** list. Blocked auto-update prompt and 3 s BOOT calibration during SD installs. Added read-only `slots`, `sdInstall`, and `allowUnsigned` to authenticated `/api/status` only.
- **Tests & Docs (`tests/test_sd_firmware_logic.c`, `.github/workflows/ci.yml`, `scripts/host_tests.py`, `APPS_AND_SLOTS.md`, `USER_MANUAL.md`, `SECURITY_MODEL.md`):** Added C unit tests for name filter, header parsing, and install decisions; wired into CI; added host invariants; documented SD card prep, signing, install/start/return, unsigned risk, and limits.

## [2.0.0] — 2026-12-22 (HTTPS web UI, credential hardening & key provisioning guide)
### Security / added
- **HTTPS Web UI (`web_tls_logic.h/.c`, `web_tls.h/.c`, `web_server.c`, `sdkconfig.defaults`, `CMakeLists.txt`):** Replaced the plain-HTTP API server with `esp_https_server` on port `443` (10 KB stack, 3 sockets, LRU purge, session tickets off, never falls back to plain HTTP). Generates a per-device ECDSA P-256 key and self-signed X.509 v3 certificate (SHA-256, 16-byte random positive serial, `CN=RL Phantom`, SAN DNS `rl-phantom.local`, `CA:FALSE`, `digitalSignature`, `serverAuth`, valid `2026-01-01` to `2045-12-31`) on a one-shot 8 KB task using mbedTLS entropy + `ctr_drbg`, stored as DER in NVS `rlp_tls` with a commit marker and validated on load. Temporary key buffers are zeroized. Added a minimal port `80` redirect server (3 KB stack, 2 sockets, single wildcard GET handler) returning `301` to `https://<device-ip>/` using `rlp_net_get_status()` (never the `Host` header). Added `X-Frame-Options: DENY` and `Referrer-Policy: no-referrer` headers and updated the Security Notice card.
- **Memory and robustness:** The Web UI pauses during firmware downloads (HTTPS plus a download left 5.7 KB of heap in a hardware test), progress is logged every 10%, `CONFIG_LWIP_MAX_SOCKETS=15`, TLS handshakes time out after about 5 s, and a low-memory failure while loading the certificate no longer replaces it.
- **Forget / Defaults:** Also replace the previous configuration copy (`cfg_prev`), which kept the removed Wi-Fi password.
- **LCD HTTPS & Fingerprint (`app_ui.c`):** Updated URLs to `https://` and added `Cert: AB:CD:...` (12 px font) on the **CONNECT** screen in Standard and Big modes without overlapping.
- **Stored Credentials & Physical Wipe (`network_manager.h/.c`, `main.c`, `system_manager.h/.c`, `app_ui.h/.c`):** Set Wi-Fi driver storage to `WIFI_STORAGE_RAM` right after `esp_wifi_init()` and erased legacy `nvs.net80211` once before `esp_wifi_init()`. Stopped printing the Web Admin PIN on serial (`[RLP24] WebAdminPIN: see LCD (CONNECT/SETTINGS)`). Added physical-LCD-only **`Wipe Device (SD kept)`** in **SETTINGS** (`rlp_sys_wipe_device()`, two-tap confirmation, refuses while downloading, stops Web UI/Wi-Fi, shows `Wiping...`, erases and verifies `nvs`, `storage`, and `coredump` in 64 KB chunks while feeding TWDT, preserves `otadata`/app slots/`phy_init`/SD card, shows error screen on partial failure, restarts on success).
- **Scripts & Tests (`scripts/ota_drill.py`, `scripts/test_web_security.py`, `scripts/host_tests.py`, `tests/test_web_tls_logic.c`, `.github/workflows/ci.yml`):** Switched scripts to HTTPS with optional `--cert-fp` peer certificate DER SHA-256 pinning (warns when omitted, rejects prefixes `< 8` bytes, refuses to send PIN on mismatch). Added `test_web_tls_logic.c` to CI and security invariants to `host_tests.py`.
- **Docs (`KEY_PROVISIONING.md`, `SECURITY_MODEL.md`, `SECURITY_ARCHITECTURE.md`, `KNOWN_ISSUES.md`, `USER_MANUAL.md`, `FIRMWARE_RELEASE_GUIDE.md`, `HARDWARE_DRILLS.md`):** Added owner key provisioning guide (including Secure Boot / Flash Encryption status and honest code gaps), removed stale key-approval/OTA-drill pending claims and Windows user paths, and documented remaining security limits.

## [2.0.0] — 2026-12-22 (Key staging and firmware download fixes)
### Fixed
- **Firmware download (`github_manager.c`):** A download failed at about 10% because the TLS layer could not allocate 16 KB on a fragmented heap. Interrupted downloads now resume from the last written byte with an HTTP range request (up to 5 retries, waits for Wi-Fi). The SHA-256 and signature checks still cover the whole image. Files larger than the manifest size are refused, and the error text names the cause instead of `HTTP=200`.
- **Memory (`sdkconfig.defaults`, `app_ui.c`, `web_server.c`, `ili9341_driver.c`, `xpt2046_driver.c`, `github_manager.c`):** Free heap while running rose from about 70 KB to 113 KB. LVGL pool 56 -> 40 KB (worst case measured 25 KB in a 32-bit PC build), one release list instead of two copies, test pattern buffer allocated on use, smaller Wi-Fi buffers, a small scheduler task for automatic checks, and touch polling that no longer allocates a DMA buffer each time.
- **Signing key staging (`crypto_verify.c`, `pem_text.h/.c`, `tests/test_pem_text.c`, `CMakeLists.txt`):** Staging a public key in the Web UI crashed the board with a stack overflow in `httpd`, because several 2 KB buffers sat on a 6 KB stack. Key buffers are now 512 B, and the build fails if one function uses more than 1536 B of stack. Pasted keys are normalized (line endings and outer whitespace) so the fingerprint does not depend on how the text was pasted.

## [2.0.0] — 2026-12-22 (UI polish, eye boot animation, smart calibration & text sanitizer)
### Added / changed
- **UTF-8 Text Sanitizer (`firmware/ui/ui_text.h/.c`, `app_ui.c`, `main.c`, `update_manager.c`, `scripts/host_tests.py`):** Added pure C `rlp_ui_text_sanitize()` allowing printable ASCII, `\n`, `U+00B0`, `U+2022`, and the 60 compiled LVGL 8.3 FontAwesome symbol codepoints; drops controls/CR/zero-width/variation selectors/BOM/combining marks and invalid UTF-8; normalizes spaces, dashes, quotes, ellipsis, arrows, `(c)`/`(r)`/`(tm)`, `x`, and Latin-1/Latin Extended-A letters; collapses unmapped runs to a single `?`. Sanitized external/logged UI labels and buttons via single-threaded static scratch buffers while preserving raw SSID bytes for Wi-Fi joining. Replaced non-ASCII string literals in compiled firmware sources and added an ASCII-only string literal invariant to `scripts/host_tests.py`.
- **Smart Touch Calibration (`config_logic.h/.c`, `xpt2046_driver.h/.c`, `main.c`, `app_ui.c`):** Added `rlp_cfg_touch_cal_usable()` and `rlp_cfg_sanitize()` clearing of unusable `touch_cal_valid`. Boot now runs calibration only when `touch_ok` and no usable calibration is saved (otherwise logs `"Using saved touch calibration"`). Shared `rlp_touch_calibrate_and_save()` between `main.c` and `app_ui.c`, added a non-blocking 3-second `BOOT` hold escape hatch while `RUNNING` (disabled while asleep, during wake hold, or during OTA download), waited for `BOOT` release before accepting a skip press, and added opposite-corner consistency validation (`<20%` of span) with up to 2 retries.
- **Eye Boot Animation (`firmware/ui/boot/eye_render.h/.c`, `ui_boot.h/.c`, `main.c`, `CMakeLists.txt`):** Added integer/fixed-point almond eye renderer (radial iris fibres, anti-aliased edges, glint that trails the gaze, zero per-pixel float/sqrt) and a 2.9 s timeline (open, saccades, blink, center hold, accelerating zoom to theme bg). Displays a static half-open eye during boot steps and runs `rlp_ui_boot_finish()` only on normal boot AFTER `rlp_update_mark_healthy()` and `rlp_sys_boot_record_healthy()`, skippable via `BOOT` or touch.
- **On-Device UI Polish (`app_ui.c`):** Added reusable 3-second two-tap `"Sure?"` confirmation for destructive actions (Defaults, Rollback, delete file, forget network, Clear PAT, Reject Key), header Wi-Fi symbol colored by state + compact heap counter, floating rounded toast pill (hidden when empty), semantic color constants, consistent button geometry/pressed feedback, and clearer button/status labels (`Calibrate`, `Releases`, `Clear PAT`, `Check`, `Channel`, readable Firmware lines).
- **Tests & CI (`tests/test_ui_text.c`, `tests/test_eye_render.c`, `tests/test_core_logic.c`, `.github/workflows/ci.yml`):** Added unit tests for `rlp_ui_text_sanitize()`, `rlp_eye_timeline()` / `rlp_eye_render_rows()`, and `rlp_cfg_touch_cal_usable()` / sanitize. Wired the new C tests into CI.

## [2.0.0] — 2026-12-22 (Priority 2 reliability)
### Added / changed
- **Pure Boot Logic Extraction (`boot_logic.h/.c`, `system_manager.h/.c`, `diagnostics_manager.c`, `main.c`, `CMakeLists.txt`):** Extracted consecutive-failure counting on load, recovery/safe/normal mode selection, and the offline critical health gate (32768 B heap limit, unchanged check order and reason strings) into `boot_logic.h/.c` with no ESP-IDF includes. Existing public signatures and persisted NVS struct layout (`rlp_boot_persist_t`) are unchanged; ESP reset-reason mapping stays in `rlp_sys_is_crash_reset()`.
- **OTA Transaction Recovery Fix (`ota_txn_logic.c`, `tests/test_core_logic.c`, `OTA_TRANSACTION_SYSTEM.md`):** Fixed `rlp_txn_recover()` so `INSTALLING` with `is_pending_verify == true` advances to `PENDING_VERIFY` with no error text and re-seals instead of falsely recording `ABORTED`, allowing `main.c` to proceed to `HEALTH_CHECK` and `COMMITTED`. Updated `test_txn_power_loss_every_state` and transaction docs.
- **Fault-Injection Drill Builds & Release Guard (`platformio.ini`, `main.c`, `scripts/release.py`, `BOOT_RECOVERY.md`):** Added `cyd_drill_fail_gate` (`-DRLP_DRILL_FAIL_GATE=1`) and `cyd_drill_crash` (`-DRLP_DRILL_CRASH=1`) extending the unchanged default env. Drill code is strictly under `#ifdef`, activates only when `ota->pending_verify` is true, logs a `"DRILL BUILD"` warning at boot, and embeds `RLP_DRILL_BUILD` (kept by the linker). `scripts/release.py` refuses to package any `firmware.bin` containing `RLP_DRILL_BUILD`.
- **Host Tests & CI (`tests/test_boot_logic.c`, `.github/workflows/ci.yml`, `scripts/host_tests.py`):** Added `test_boot_logic.c` covering gate failures/order, heap boundary `32767`/`32768`, crash counts `0-4`, button/diag overrides, requested safe mode, and pending-verify counting. Added `libcjson-dev`, `test_boot_logic`, and `test_manifest_logic` to CI with `-std=gnu11 -Wall -Wextra -Werror`, and matching invariants to `scripts/host_tests.py`. (Firmware build and hardware drills were not run in this task.)

## [2.0.0] — 2026-12-22 (Priority 1 security fixes)
### Security / changed
- **Fail-Closed OTA (`github_manager.c`):** Removed the unsigned fallback path (`RLP_SIG_NO_PUBKEY` and optional `manifest.json`/`.sig`). `download_task()` now aborts before any network or flash work when no trusted key is provisioned, the key is revoked, or `manifest.json`/`.sig` is missing; a failed `.sig` fetch always aborts; and installation proceeds only when `rlp_crypto_verify_ecdsa()` returns exactly `RLP_SIG_VERIFIED`. Factored repeated abort handling into `abort_download()`, preserving txn state, history log, and short LCD status messages. Reset `s_status.downloading` if `xTaskCreate()` fails in `rlp_gh_start_download_install()`.
- **Downgrade Replay Fix (`update_manager.c`):** `rlp_update_stage_commit()` rejects an image whose embedded version differs from the unsigned manifest version.
- **Web UI Endpoint Auth & Reduced Public Status (`web_server.c`):** Added `require_auth(req, false)` to `GET /api/files`, `/api/wifi`, and `/api/gh/releases`. Changed `GET /api/status` to return `200` with only `{authRequired, locked: true, version, theme}` without a valid session (including invalid tokens), and the full payload plus `locked: false` when unlocked. Updated embedded JS to render locked state without missing-field errors, skip protected fetches while locked, fill forms on first unlocked refresh, refresh the active tab on unlock, and avoid 3 s poll toast spam.
- **Embedded JS Injection Fix (`web_server.c`):** Replaced inline `onclick` handlers built from untrusted SSIDs and filenames in `loadWf()` and `loadFiles()` with DOM APIs (`createElement`/`textContent`), `data-*` attributes, and delegated `addEventListener` handlers. Verified remaining inline `onclick` handlers use only static literals.
- **Tests & Docs (`scripts/host_tests.py`, `scripts/test_web_security.py`, `SECURITY_MODEL.md`):** Added host invariants for fail-closed OTA, protected GET routes, reduced public `/api/status`, and inline-handler safety; updated `test_web_security.py` for reduced public status, invalid-token status, and new 401 routes. Added C tests for the full OTA transition matrix, power loss in every state, and version edge cases. (Firmware build and host tests pass; hardware verification pending.)

## [2.0.0] — 2026-12-21 (Configurable 6-digit web admin PIN)
### Added
- **Configurable Admin PIN (`configuration_manager.h/.c`, `web_server.h/.c`, `app_ui.h/.c`, `main.c`):** Added optional persistent 6-digit numeric PIN stored in isolated NVS namespace `rlp_sec/web_pin` (never in `rlp_cfg`, backups, logs, diagnostic exports, or API responses). Changing or clearing the PIN immediately reloads it and invalidates active Web UI sessions.
- **UI Controls:** Added **`SETTINGS -> Set PIN`** (`RLP_VIEW_PIN` with numeric keypad, `Save`, `Random`) and Web UI **Theme & UI -> Admin PIN** card (`webPin` / `clearWebPin`). Factory reset (`Defaults`) clears custom PIN back to random per-boot. UART0 logs `[CUSTOM]` instead of printing a custom PIN value.

## [2.0.0] — 2026-12-21 (Foundation v1.0 engineering completion)
### Added / changed
- **Crypto Key Hardening (`crypto_verify.h/.c`, `storage_manager.c`, `main.c`):** Strict `MBEDTLS_ECP_DP_SECP256R1` (P-256) curve validation, duplicate active-key rejection (`ESP_ERR_INVALID_SIZE`), atomic `.tmp` + `rename()` staging, non-destructive `release_pub.bak` approval swap, and boot-time `rlp_crypto_recover_key_files()`. Protected `release_pub.bak` and `pending_pub.tmp` from deletion. Generated offline ECDSA P-256 keypair outside the repo (`key of this project`).
- **Signed Release Pipeline & CI (`scripts/sign_release.py`, `scripts/generate_manifest.py`, `scripts/release.py`, `.github/workflows/ci.yml`, `.gitignore`):** Added P-256 curve & `0xE9` image checks, immediate self-verification, `alg`/`key_id` manifest fields, unified `release/` bundle builder with `SHA256SUMS` + `RELEASE_NOTES.md` + private-key leak abort, GitHub Actions CI running `host_tests.py` + `gcc` C unit tests + PlatformIO build (no private keys in CI), and `.gitignore` entries for `keys/`, `release/`, `*.pem`, `*.key`, `*.sig`, `.env`.
- **13-State Pure OTA Transaction Engine (`ota_txn_logic.h/.c`, `ota_txn.h/.c`, `github_manager.c`, `main.c`):** Extracted pure host-testable state machine (`IDLE -> REQUESTED -> DOWNLOADING -> DOWNLOADED -> HASH_VERIFIED -> SIGNATURE_VERIFIED -> READY_TO_INSTALL -> INSTALLING -> PENDING_VERIFY -> HEALTH_CHECK -> COMMITTED`, plus `ABORTED`/`ROLLED_BACK`) with CRC32 validation, transition guard, and power-loss recovery.
- **Future SD-Card HAL (`storage_manager.h/.c`, `sd_driver.c`):** Real SD free MB via `esp_vfs_fat_info()`, `rlp_storage_backend_t`, `rlp_storage_sd_mount/unmount/available`, `rlp_storage_ensure_sd_layout()` (`/sdcard/{firmware,backups,libs,apps,reports,recovery}`), `rlp_storage_exists()`, `rlp_storage_write_atomic()`, and `rlp_storage_copy_file()`.
- **Foundation OS Module Registry (`module_manager.h/.c`):** Expanded all 15 descriptors with 9-state lifecycle (`DISCOVERED..OFFLINE`), GPIO pins, deps, `min_fw_ver`, `flash_est_kb`, `ram_est_kb`, permission bitmasks, and `build_profile` (native executable plugins disabled).
- **Web UI Audit Hardening (`web_server.c`, `scripts/test_web_security.py`):** Added duplicate-key `400` response, blocked `autoCheck=1` on empty or `RLPhantom24` repo (`400`), added `<strings.h>`, and expanded `test_web_security.py` with path-traversal, malformed JSON, oversized body, and blocked-repo tests.
- **Tests & Docs (`tests/test_core_logic.c`, `scripts/host_tests.py`):** Expanded C unit tests with `v3->v4` migration, `RLPhantom24` guard, and full `ota_txn_logic` transition/CRC32/recovery suite; added `ARCHITECTURE.md`, `BOOT_RECOVERY.md`, `FIRMWARE_RELEASE_GUIDE.md`, `SECURITY_MODEL.md`, `SD_STORAGE_ARCHITECTURE.md`, `USER_MANUAL.md`.

## [2.0.0] — 2026-12-21 (OTA size trim, hard budget & repo isolation)
### Changed
- **OTA Flash Trim & Hard Budget (`sdkconfig.defaults`, `xpt2046_driver.c`, `scripts/host_tests.py`):** Disabled 25 unused LVGL widgets (`CHART`, `CALENDAR`, `TABLE`, `METER`, `MENU`, `LIST`, `MSGBOX`, `SPAN`, `SPINBOX`, `SPINNER`, `TABVIEW`, `TILEVIEW`, `WIN`, `ARC`, `CANVAS`, `CHECKBOX`, `DROPDOWN`, `LINE`, `ROLLER`, `SWITCH`, `ANIMIMG`, `COLORWHEEL`, `IMGBTN`, `LED`, `GRID`, `THEME_BASIC`) and `LV_FONT_MONTSERRAT_16` (calibration title uses `MONTSERRAT_20`). Reduced `firmware.bin` by **66,496 B** (`1,379,920 B` / `75.2%` -> **`1,313,424 B` / `71.6%`**, **`509 KB` free**). Enforced hard release budget in `host_tests.py`: **warn `>=72%`, fail `>78%`**. Live `COM3` diagnostics flipped back from `DEGRADED` to **`HEALTHY`**.
- **Repository Isolation (`rlp_version.h`, `config_logic.c`, `configuration_manager.c`, `github_manager.c`, `app_ui.c`):** Cleared default `RLP_DEFAULT_REPO_OWNER/NAME` to `""`/`""`, defaulted `auto_check_updates = 0`, ran `rlp_cfg_sanitize()` on load of existing valid `v4` configs, and blocked empty/invalid repos plus the separate `RLPhantom24` Arduino repo across `auto_check_task()`, `test_connection()`, and `fetch_releases()` (`Blocked: RLPhantom24`).
- **Live Security Test Suite (`scripts/test_web_security.py`):** Added automated LAN test harness covering public route checks, secret-leak checks, `401` unauthorized rejection, valid PIN auth, `GET /api/logs` + `GET /api/diag`, CSRF rejection, protected-file deletion block, two-step `/api/pubkey` staging, logout invalidation, and 5-fail `429` rate limiting.

## [2.0.0] — 2026-12-21 (Bootloader hardening, security & reliability pass)
### Added
- **Structured Boot Health Gate & Safe Mode (`system_manager.h/.c`, `diagnostics_manager.h/.c`, `main.c`):**
  - Persisted `rlp_boot_state_t` in NVS (`rlp_sys/bstate`, magic `0x524C4254`) tracking `boot_count`, `consecutive_fails`, `last_reset_reason`, `last_boot_result`, `current_slot`, `prev_slot`, `prev_good_version`, `recovery_reason`, and `safe_mode_requested`.
  - Crash-reset discriminator (`rlp_sys_is_crash_reset()`): only `PANIC`, `INT_WDT`, `TASK_WDT`, and `WDT` increment `consecutive_fails`; ordinary `POWERON`, `SW`, and `BROWNOUT` restarts do not trigger false recovery.
  - Offline-only boot health gate (`rlp_diag_boot_gate_ok()`): verifies flash, partition table, image validity, HW compat, NVS, and heap (`>=32 KB`). Never fails on Wi-Fi, GitHub, SNTP, SD, or touch failures. Auto-rolls back `PENDING_VERIFY` images on critical failure.
  - Dedicated **`RLP_SYS_SAFE_MODE`** (`safe_mode_requested || consecutive_fails == 2`): disables Wi-Fi, GitHub auto-checker, and Web UI while preserving diagnostics, config restore, rollback, and reboot.
- **ECDSA P-256 Key Lifecycle & Protected Provisioning (`crypto_verify.h/.c`, `github_manager.c`, `app_ui.c`):**
  - SHA-256 key fingerprint + `key_id`, key version counter, persistent NVS revocation list (`rlp_keys/revoked`, max 4), optional `RLP_ROOT_PUBKEY_PEM` transition-verification hook, and `RLP_SIG_REVOKED_KEY` enforcement inside OTA download verification.
  - Protected two-step key provisioning: Web UI `POST /api/pubkey` stages `/storage/pending_pub.pem` (blocking invalid/revoked keys) and requires physical LCD **`Approve Key` / `Reject Key`** inside **HARDWARE**.
- **Transactional OTA (`ota_txn.h/.c`, `github_manager.c`, `update_manager.c`):**
  - Persistent CRC32-protected NVS record (`rlp_txn/txn`, magic `0x5254584E`) tracking `IDLE` through `REQUESTED`, `MANIFEST_OK`, `DOWNLOADING`, `VERIFIED`, `FLASHED_PENDING`, `COMMITTED`, `ABORTED`, `ROLLED_BACK`, plus power-loss recovery on boot. See `OTA_TRANSACTION_SYSTEM.md`.
- **Network Resilience (`network_manager.c`, `github_manager.c`):**
  - Exponential backoff reconnect timer (`2s -> 4s -> 8s -> 16s`, max 4 attempts).
  - Bounded HTTPS retry (1 retry after `1000 ms` on transient/5xx errors; never retries 4xx or rate-limit) and case-insensitive `Content-Type: text/html` captive-portal rejection on JSON endpoints.
- **Web UI Security (`web_server.h/.c`, `main.c`):**
  - Per-boot random 6-digit Admin PIN (`esp_fill_random()`, displayed on physical LCD **CONNECT**/**SETTINGS** and UART0 only — never persisted in `boot.log`).
  - `POST /api/auth` issuing 128-bit random `token` + `csrf` (`1800 s` TTL, max 2 sessions), constant-time comparisons, 5-fail/60s rate limiter (`HTTP 429`), `POST /api/logout`, `X-Content-Type-Options: nosniff`.
  - Requires `X-RLP-Token` on `/api/logs` & `/api/diag`, and `X-RLP-Token` + `X-RLP-CSRF` on all state-changing `POST` endpoints.
  - Added `GET /api/diag` plain-text report download, `POST /api/system` `"safe_mode"` action, slug validation in `h_settings`, protected-file check in `h_file_del`, and honest plain-HTTP LAN banner.
- **Config & Storage Reliability (`configuration_manager.c`, `storage_manager.h/.c`, `diagnostics_manager.h/.c`):**
  - Previous-known-good `cfg_prev` NVS fallback (`cfg_bin -> cfg_prev -> /storage/config_backup.bin -> defaults`) and atomic SPIFFS backup (`.tmp` + `fflush` + `rename()`).
  - `spiffs_free_kb` + `<48 KB` low-space warning, protected system file list (`release_pub.pem`, `pending_pub.pem`, `config_backup.bin/.tmp`, `boot.log`, `update_hist.log`, `diag_last.txt`), stale `.tmp`/`.part` cleanup on boot, `main_stack_hwm_bytes`, and `rlp_diag_export_text()` / `rlp_diag_save_snapshot()` (`/storage/diag_last.txt` + **SYSTEM → Export**).
- **Automated Checks (`scripts/host_tests.py`, `tests/test_core_logic.c`):**
  - Added `test_hardening_invariants()` (OTA txn states, Web auth/CSRF/staging, revocation/captive-portal checks, protected storage, crash-reset filtering, `NULL s_lock` guard, C trigraph scan).

### Fixed
- **Safe Mode / Recovery `NULL` Mutex Panic (`network_manager.c`, `diagnostics_manager.c`):** Live `COM3` testing revealed `rlp_net_get_status()` dereferenced `s_lock` (`NULL` when Wi-Fi is disabled in Safe Mode/Recovery) when called by `rlp_diag_export_text()` -> `rlp_diag_save_snapshot()`. Guarded `rlp_net_get_status()`, `rlp_net_connect()`, and `rlp_net_disconnect()`, and moved `rlp_diag_save_snapshot()`'s buffer to heap (`malloc(1536)`). Verified clean idle Recovery boot on `COM3`.
- **Recovery Button UX (`app_ui.c`):** Hidden `SafeMode` button when already inside `RECOVERY` or `SAFE_MODE` (showing `Restore`, `Rollback`, `Reboot`) so users never confuse `Safe` with normal exit reboot.
- **Revoked Key Enforcement (`github_manager.c`):** Added missing `RLP_SIG_REVOKED_KEY` check in `download_task()` abort condition.

---

## [2.0.0] — 2026-12-20 (Network bootloader & system foundation)
### Added (web UI discrete mode / black screen toggle)
- **Discrete Mode (`web_server.c`, `app_ui.c`):** Runtime black-screen toggle (`discrete: 0|1`) with `BOOT` button physical wake fail-safe.

### Added (embedded web UI, big accessible mode, manifest & `.sig` verification)
- Embedded `esp_http_server` Web UI, Big / Accessible Mode (schema `v4`), `manifest_logic.c` + `generate_manifest.py`, detached `.sig` fetch + ECDSA P-256 verification, expanded modular metadata, zero-hscroll UI + Custom Theme Maker (schema `v3`), TLS cert bundle fix (`MAX_CERTS=200`), Wi-Fi `ESP_ERR_WIFI_CONN` fix, Wi-Fi scan stack fix, and LovyanGFX-compatible 57-byte XPT2046 touch driver.

## [1.0.0-p1] — 2026-12-20
- Initial native ESP-IDF 5.5.3 dual-OTA Phase 1 foundation (`backup-phase1-8f68987`).
