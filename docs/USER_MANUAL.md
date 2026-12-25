# OverSeer manual

## First start

1. Power the board over USB. If no calibration is stored, tap the four corners. On a board without touch, press **BOOT** shortly to go to the next button, and hold it for a second and let go to press.
2. **Settings > Connection > Wi-Fi > Scan**, pick a network, enter the password, **Join**. Four networks are remembered.
3. **Get apps**, or put `.bin` files into `/firmware` on a FAT32 card and open **My apps**.

## Screens

- **Home:** the installed app with **Start**, then **My apps**, **Get apps**, **Files**, **Settings**.
- **My apps:** files in `/firmware`. Tap the play button to switch to an app at once, or tap the row for details and **Install**. Tap **Rescan** after changing the card. If the installed app has no file on the card, switching asks for a second tap.
- **Get apps:** on the `ESP32-2432S024R`, it opens on **Picks** (apps with a build for this board, not checked). The order button cycles **Picks**, **Popular**, **Name**, **New** for the LauncherHub list. **Install** writes to flash, **Save** keeps the file on the card, The arrows beside the version choose another one. **More** shows the full description, size, file name and project page.
- **Find files:** the button under **Get apps > Search**, or **Settings > Apps > Find files**. Type words, `owner/project`, or the address of a file. The button below the field chooses the kind of file. Tap a project to see its files, and tap a file to save it: apps to `/firmware`, everything else to `/downloads`. **All .zip** saves the whole project. The files come from strangers and nobody checked them. GitHub allows about 10 searches a minute and 60 other requests an hour.
- **Files:** browse the card. **Edit** beside a folder, or a tap on a file, offers copy, move, rename and delete, and for a file [**Encrypt**](#encrypted-files). To paste, open the target folder and tap **Paste**.
- **Settings:** six groups. **Connection** (Wi-Fi, web, remote access, other board), **Screen** (accessibility, display, clock), **Apps** (space, permissions), **Start-up** (autostart, RESET, recovery, first setup), **Security** (lock, vault, privacy, erase), **System** (update, backup, self-test, logs).
- **BOOT button:** works on every screen, so a broken touch panel does not lock you out. Hold it for one second: a frame shows what is selected. Then: short press = next, hold and let go = press, hold for 2.5 seconds = back. The frame turns thick when letting go will press. A finger on the screen removes it, and a short press of BOOT is the off switch of the display again. In Recovery the frame is always there.
- **Settings > Screen > Accessibility:** large buttons and text, high contrast, how long messages stay (this also gives more time for a second tap), **Touch: Steady** for hands that shake, and **BOOT button: Control**, which keeps the frame all the time.
- **Settings > System > Self-test:** shows the colors, writes to the SD card, looks for Wi-Fi networks, and tests the light and the touch screen in five places.
- **Upright:** **Settings > Screen > Display > Upright** turns the picture by 90 degrees. **Flip** turns it upside down. You do not need to calibrate again.

Red buttons need a second tap.

## Installed app

Tap the app on Home to see its version, check for updates, choose another version, open its data, or remove it. **Update ready** on Home means a newer version is in the list. Apps without a version date show **Reinstall** instead of an update.

**Back to OverSeer:** press **RESET** on the board (you can change this under [Start-up](#start-up)). After a large app this takes about 12 seconds and needs the SD card, see [APPS_AND_SLOTS.md](APPS_AND_SLOTS.md#large-apps).

## Clock

Tap the time on Home, or open **Settings > Screen > Clock**. The arrows choose the time zone. The last button switches between 24 and 12 hours. The board has no clock battery, so it needs Wi-Fi to get the time after a power cut. The screen stays on while the clock is open.

## Start-up

**Settings > Start-up > Autostart, RESET** can start the installed app a few seconds after power-on. Any touch stops the countdown.

**RESET button** on the same screen chooses what RESET and power-on do while an app runs:

- **To OverSeer** (default): the launcher comes back.
- **Stay in app:** the app starts again. To get back, press **RESET**, release it, and hold **BOOT** while the light on the board is green (two seconds). Do not hold BOOT while you press RESET: that starts the chip's USB download mode.

This needs bootloader version 5, flashed once over USB. An app that keeps crashing still ends in the launcher.

## Apps on their side or upside down

- **Size fix, automatic:** some apps turn the picture but keep the upright size, so it is cropped and on its side. OverSeer finds that in the program and corrects it during the install. Install the app again if it was installed before.
- **Settings > Start-up > Start animation:** off starts OverSeer without the eye. On plays it after power-on, RESET and at the first start.
- **Settings > Screen > Display boost:** **Auto** finds the fastest safe speed of the display at each start, **Off** uses the standard speed. A change counts from the next start, and switching it tests the display again. **System info** shows what it reached. If the picture flickers or shows wrong pixels, choose **Off**. Apps are not affected.
- **Settings > Screen > Idle screen:** a dim eye or a dark screen when the display sleeps.
- **Settings > Apps > Apps: Wi-Fi** and **Apps: Bluetooth:** block a radio for apps you install from then on. Install an app again to change it.
- **One app:** open it in **My apps** and tap **Options**. **Pin in My apps** keeps it at the top of the list. **Wi-Fi** and **Bluetooth** can be **Allowed** or **Blocked** for this app only, whatever **Settings > Apps** says; this counts from its next install. The web page has the same under **Files**, folder `/firmware`, **Options**.
  - The choice belongs to the name of the app. It stays through updates and when you rename the file here. A file renamed on a computer, or a download with another name, starts again with the settings for all apps.
  - A signed app cannot be changed. If you block its radio, it is not installed.
- **Settings > Apps > Apps: LED light:** **Blocked** keeps the coloured light off in every app, from its next start. If RESET stays in the app, a RESET gives the light back to the app until you start it from OverSeer again.
- **Settings > Apps > Turn new apps:** turns the picture of every app you install from then on by 180 degrees. Touch does not turn with it; calibrate it in the app if the app can do that.

## Lock

**Settings > Security > Lock, self-destruct** asks for a code of 6 to 12 digits first. The same code locks, opens and erases the board. Nobody can read it again, so keep it safe.

The screen asks for the code once. It then counts for five minutes from the last use, until the display goes dark or the board locks. **Erase now**, **Remove code** and unlocking always ask.

- **Lock when dark:** locks the screen when the display goes dark: after the sleep time in **Settings > Screen > Display**, or at once after a short press of **BOOT**. The web page goes on behind its PIN and shows **Unlock the screen** under **System**. RESET does not open it.

- **Lock now** at the screen, or **System > Lock this board** on the web page. The board then shows only a lock screen, and the web page only **Unlock** and, if allowed, **Erase this board**. No app starts.
- **It stays locked** after RESET and after a power cut, in safe mode and in Recovery too, until the code is entered at the board or on the web page. On the web page you need the PIN as well.
- **Lock at every start:** every start of OverSeer asks for the code, also when you come back from an app. RESET then always goes to OverSeer; **Stay in app** cannot be chosen.
- While it is locked, holding BOOT for 8 s still starts the touch calibration, so a wrong calibration cannot lock you out.
- **If you forget the code**, only a USB flash that erases the whole chip helps. Everything on the board is lost then, not the SD card.

What it cannot do:

- It protects OverSeer, not the chip. Someone with a USB cable can read or replace what is on the board, and anyone can take out the SD card. Use the self-destruct if the content matters more than the board.
- While an app runs, OverSeer does not: the web page cannot lock the board then. With **Lock at every start** it is locked as soon as someone presses RESET.

## Self-destruct

**Settings > Security > Lock, self-destruct** also erases the settings, Wi-Fi passwords, keys, the installed app with its data, and three folders on the SD card with **everything in them**, also files you put there yourself: `/overseer` (saved app data), `/firmware` (your apps) and `/launcher` (launcher copies). The launcher stays, so the board starts like a new one. **There is no way back.** Everything is off until you set a code at the screen.

- **Web page may erase:** the System tab then has a button that asks for the code and the word ERASE.
- **Red herring:** while the board erases, the screen shows an update being installed.
- **Erase whole SD card:** off by default. If on, **everything** on the card goes, also photos and files of other apps, which can hold Wi-Fi passwords. The card gets an erase command for its whole memory and then a new, empty file system. Then OverSeer checks that the card is empty and works, and tries once more if not. If the card does not carry out the command, OverSeer says so (not with the red herring).
- **Dead man's switch:** the board erases itself when nobody entered the code for 1, 3, 7, 14 or 30 days. Home and the web page remind you before. At the end a countdown of 15 minutes runs on the screen; the right code stops it.
- **When time is up:** **Erase**, or **Lock** if you only want the board to be useless for others until you are back. Then nothing is erased.
- **Disable after erase:** off by default. At the end the launcher goes too, and the board does **not start any more**: the screen stays dark until someone flashes it again over USB. The chip is not damaged. Not tested on a board yet.
- **Check in** starts the time again, on the screen or the web page.
- Five wrong codes lock it for a minute, then longer each time.

What it cannot do:

- The switch works **only while OverSeer runs**. While an app runs or the power is off, nothing is erased; OverSeer catches up at its next start when the clock is set.
- While the switch is on, autostart waits: OverSeer has to run to get the time.
- The board has no clock battery. Without Wi-Fi, only the time OverSeer was switched on counts.
- The reminder and the 15 minute countdown are visible to anyone who holds the board, also with the red herring. Only the erasing itself is hidden.
- Wrong codes lock the check-in as well. If someone keeps entering wrong ones, you cannot check in for up to an hour.
- Other files on the SD card stay, unless **Erase whole SD card** is on. After the restart OverSeer makes an empty `/firmware` and a new launcher copy in `/launcher`.
- App data, settings and lists on the card are overwritten before they are deleted. Large files in `/firmware` and `/launcher` are only deleted and can be recovered with special tools, and a card can keep old copies that nobody can reach from outside. Destroy the card if that matters.
- The card has to be in the board. With several large saved apps the erasing can take a minute or more.
- Someone who takes the board can keep it without power, or read the flash with a USB cable.

## Secrets vault
Without the vault, saved passwords are readable in the board's memory, for anyone with a USB cable and for every installed app. The vault encrypts them with a passphrase: Wi-Fi networks, hotspot, web PIN, GitHub token and the keys of the board. It is off until you turn it on. Tested on one board: turning it on and off, a restart, a wrong and the right passphrase. The rest is checked on the PC.

**Turn on:** **Settings > Security > Secrets vault > Turn on**.

1. If the SD card has saved app settings, OverSeer offers to delete them: they are not encrypted and may hold passwords.
2. The board shows **six random words**. Write them down on paper, then tap **Use** and type them in. **Others** shows new words. **My own** lets you choose: five or more random words, at least 16 characters, not only digits, not the code of the lock.
3. Keep the paper in a safe place, not with the board. **Nobody can recover a forgotten passphrase.** Only **Wipe device** helps then, and it erases everything.
4. The board restarts, erases the old copies and asks for the passphrase. Do not unplug it meanwhile. If the power fails, it goes on at the next start.

**At each start**, also after RESET from an app, OverSeer asks for the passphrase. **Skip** goes on without it: apps, files and settings work, but Wi-Fi, the hotspot and the web page stay off. Enter it later by opening **Wi-Fi** or **Secrets vault**. After five wrong tries you have to wait.

**Autostart** still works: the time runs on the passphrase screen, and a touch stops it. **Remote lock and erase** work only after the passphrase. The right passphrase also counts as a check-in for the self-destruct timer. If that timer runs out while the vault is locked and the board does not know the time, the board locks and erases nothing.

**Lock now** closes the vault again with a restart. **Auto** does the same after 10, 30 or 60 minutes without use; it is off at first. After that the web page is gone until somebody enters the passphrase at the board.

**Change passphrase** and **Turn vault off** are in the same place and ask for the passphrase. After turning it off, all passwords are readable again.

What it cannot do:

- A fake launcher can steal the passphrase. If a stranger had the board, check it first with `python scripts/check_board.py --port COM3`, or flash OverSeer again.
- While the vault is open, someone who holds the running board may be able to read its memory. Lock the vault or cut the power before you leave the board alone.
- A weak passphrase can be guessed on a computer by someone who copied the memory.
- Apps, their data in the board, and files on the SD card that you do not encrypt are readable.

### Encrypted files
The vault must be on and open. In **Files**, tap a file, then **Encrypt**. It becomes `<name>.enc`, and the readable file is overwritten and deleted. **Decrypt** turns it back. The web page has the same buttons. Do not unplug the board meanwhile: if the power fails, the first file is still there. The next start overwrites and deletes a readable rest; that can take a while after Home appears. Other files with `.part` at the end can be deleted.

- **Write the code down:** the first time, the board shows **Key for files**, a code of 28 signs. You find it again in **Secrets vault > Key for files**. Whoever has the code opens your files.
- **On a PC:** `python scripts/open_files.py photo.jpg.enc` asks for the code and writes the readable file beside it.
- **On another board, or after a reset:** **Key for files > Enter a code**, before you encrypt anything there.
- **Before you turn the vault off,** decrypt your files or keep the code. The key is deleted with the vault.
- **Saved app data** is encrypted by itself while the vault is on. The name holds a mark of the key, so copies made with another key stay. After turning the vault off, the board cannot open them: turn it on again and enter the old key at **Key for files > Enter a code**, then use **Settings > Apps > App space > Restore data**.
- Names, folders and sizes stay readable, and so does what apps write themselves. Apps cannot open encrypted files.
- A file that was readable on the card before can perhaps be recovered with special tools. That is how cards work.

**Older launcher:** if you restore a launcher copy that does not know the vault, OverSeer warns you. Turn the vault off first.

The words come from the [EFF short word list](https://www.eff.org/dice) (CC BY 3.0 US). More: [Security model](SECURITY_MODEL.md#secrets-vault).

## Web access

1. **Settings > Connection > Web access**: choose **Wi-Fi** or **Hotspot**. The screen shows the address, the PIN and the certificate fingerprint. For the hotspot it also shows the network name and password. **Edit** changes them, makes a new random password, or hides the name. If the hotspot is on, it starts again and your devices have to join again. The web page has the same settings on its **Wi-Fi** tab.
2. Open the address. The browser warns because the board made its own certificate. Compare the fingerprint with the screen, then continue.
3. Enter the PIN. The page stays signed in while it is open, for up to 8 hours, and for 30 minutes after you close or leave it. Starting an app or restarting the board from the page does not sign you out. Five wrong PINs lock your device out for a minute, longer after each further one. Many wrong ones from several devices lock everybody out.

The page can install apps, manage SD files, edit small text files, join Wi-Fi, change settings, and edit NVS values of apps. It cannot turn on unsigned apps, approve an update key, or use **Wipe device**. It can lock the board once a code is set, see [Lock](#lock), and erase it only if you allowed that at the screen, see [Self-destruct](#self-destruct). While the board downloads, the page is offline; follow the progress on the screen.

### Live screen

The **Screen** tab shows what is on the board's screen, and you can use it with mouse and keyboard: click to tap, drag to move, and type into a text field you clicked. Enter confirms, Escape goes back.

- **Settings > Connection > Live screen** at the board switches between **Control**, **View** and **Off**. The web page cannot change that.
- Some things only work with a finger on the board: allowing unsigned apps, update keys, **Wipe device**, calibration, everything under **Lock, self-destruct**, and restoring a launcher copy.
- While a password is being typed, and on the self-destruct screens, the picture is black.
- While an app runs, the same card shows **the screen of the app**, if the app has the [monitor](#app-monitor-the-screen-of-any-app-over-usb) and the board is on the USB cable of this computer. The page changes between the two by itself. **Full screen** and **Save picture** work for both.

### Privacy

**Settings > Security > Privacy** has the made-up hardware address, the clock from the internet, and **Clear logs**. [docs/PRIVACY.md](PRIVACY.md) lists what leaves the board.

### From outside your home

The board can join your private network with WireGuard, call a relay of your own that any browser can reach, or a computer at home does it for the board. See [docs/REMOTE_ACCESS.md](REMOTE_ACCESS.md). Do not open a port in the router.

### Another board

**Settings > Connection > Other board** sends files to another OverSeer board, and shows its screen so that you can use it from here. **BOOT** ends the picture. See [docs/REMOTE_ACCESS.md](REMOTE_ACCESS.md#from-one-board-to-another).

### Search

The **Search** tab finds files on GitHub, on other sites (GitLab, the Internet Archive and npm), in the app list and on the SD card. Each source can be switched off.

- Type what you look for, such as `tetris` or `samsung tv`, and choose a type of file. **Everything useful** leaves out source code.
- `ext:html clock` shows only one ending, `clock -alarm` leaves a word out. Small typing errors are fine.
- **From any other site:** paste the address of the file, starting with `https://`, in place of the words. An address without a file ending is saved as a `.html` page, without its pictures.
- **A whole project:** paste its address, such as `https://github.com/owner/project`. The list shows its files, and the first row saves all of it as `.zip`. The board does not unpack it.
- **To the SD card:** the board downloads the file, apps to `/firmware`, everything else to `/downloads`. A file with the same name is kept, the new one gets a number.
- **Install** appears for `.bin` files. It needs **Unsigned apps**, which only the board can switch on. A `.bin` file can also be something other than an app, or made for another board: read the project page first.
- **Look inside** lists the files of further projects.

### Files over USB

The page **Files** of the web installer uses the SD card over the USB cable, without Wi-Fi. It needs Chrome or Edge on a computer.

1. OverSeer must be running, not an app. Click **Connect** and choose the port.
2. Press **Allow** on the board. It asks each time. A board without a screen does not ask.
3. Send files with the button, or drop them on the page. **Save**, **Rename**, **Move** and **Delete** are beside each file.

**Disconnect**, or **Stop** at the board, ends it. A locked board gives the page nothing.

### The file `parts-....bin`

The folder `/overseer` on the card has a file with programs that OverSeer adds to apps: for large apps, the monitor and live screens over Wi-Fi. The board downloads it by itself when it has Wi-Fi. Without Wi-Fi, the page **Files** of the installer offers **Send them**. If the file is missing, everything else works, and these installs say so.

### While an app runs

An app has the whole chip to itself, so OverSeer cannot run at the same time and its own picture stops. After **Start** the page stays open, links to the app's own web page (for apps that have one and join the same Wi-Fi), and connects again when OverSeer is back. Apps you build yourself can have [their own live screen](APP_LINK.md) over Wi-Fi.

### App monitor: the screen of any app over USB

New, off by default, and tried with two apps so far. Only for the `ESP32-2432S024R`.

1. Set **Settings > Apps > Apps: Monitor** to **USB**, or switch on **Monitor in new apps** on the web page.
2. Install the app, or install it again. The monitor is added during the install; apps that are already there stay as they are.
3. Connect the board to the computer with a USB cable and press **Start** on the web page. The browser asks for the USB port once: choose **USB Serial**. The **Screen** tab then shows the app, also after the app restarts. If you close that question, the app starts without a picture.
4. Other ways, for an app that runs already:
   - **Screen > Connect the USB cable** on the web page, in a browser with Web Serial (Chrome, Edge and relatives). This works from the computer that holds the cable.
   - Open `tools/app_screen.html` from this project in such a browser. It needs no network.
   - `python scripts/app_screen.py --port COM5` on that computer, then open the address it prints in any browser. With `--lan`, phones and other computers in your network can watch, too. The address contains a key: share it only with people who may watch and end the app.

**Back to OverSeer:** hold **BOOT** for 4 seconds, or use **End the app** on the page. Both work whatever the app does, also when RESET stays in the app. Without **Apps: Touch** the monitor shows the picture only; use the app at the board.

If an app does not start with the monitor, press RESET, switch it off and install the app again.

#### Touch in the browser

New, off by default. Set **Settings > Apps > Apps: Touch** to **Browser**, or switch on **Touch in the browser** on the web page, together with the monitor. Then install the app, or install it again. The page says **Tap the picture to use the app** if the app has it. Tap, hold and drag as on the board. Over Wi-Fi a tap takes a little longer. Everybody who sees the picture can then use the app, too. If the app does not react, it reads the touch chip in a way that the monitor cannot answer: see [Known issues](KNOWN_ISSUES.md). If taps land in the wrong place, run **Calibrate touch** and install the app again.

#### The same over Wi-Fi

New, off by default. OverSeer can also put a small module into the app that sends the picture over the app's own Wi-Fi. No cable, any browser, also on a phone.

1. Set **Apps: Monitor** to **USB+Wi-Fi**, or switch on **Also over the Wi-Fi of the app** on the web page.
2. Install the app, or install it again. If the message ends with "screen only over USB", the module does not fit this app.
3. Press **Start** on the web page, let the app join your Wi-Fi, then open **Show the screen over Wi-Fi**. In the app's own setup network, the address is that of the app, with port 8089 and the same key.

Works with apps made with Arduino-ESP32 2.0.11 to 2.0.17 that contain a web server, for example many of the small network displays and NerdMiner. Newer Arduino versions, ESP-IDF apps and apps so large that a part of them lies on the SD card get the monitor over USB only.

The app must be in a network itself. While it scans or changes the channel, the picture stops. The module needs about 9 KB of the app's memory. Every install makes a new key. Everybody who has the address can watch the app and end it, and use it if **Apps: Touch** was on. The picture and the commands are encrypted, so somebody who only listens in the network sees nothing. The page itself comes over plain HTTP: somebody who can change what the network carries could send another page and get the key. In networks that you do not trust, use the USB cable.

## Launcher updates

An update needs the space of the installed app. With an SD card, OverSeer keeps the app on the card and installs it again, with its data, when the update is done. Without a card, the app is removed; **Update ready** says so first. If unsigned apps are off, install an unsigned app again yourself from **My apps**. The first update to 2.4.0 or newer still removes the app, because the old version does not know this yet.

Set the source under **Settings > System > Update source**, then use **Launcher update**. With an approved key, only releases signed with it install, see [KEY_PROVISIONING.md](KEY_PROVISIONING.md). Without a key, the board shows a warning first: it cannot tell who made the file, and a fake one could read your saved passwords. **Install anyway** continues. That works only at the board. The new version runs once on trial and copies itself home when healthy; otherwise the old one returns.

## Backup of the settings
**Settings > System > Backup**, only at the board:

- **Back up all to SD card** saves all settings in the encrypted file `/overseer/settings.bak`: Wi-Fi networks, hotspot, web PIN, token, keys, the lock with its code, and the vault. Installed apps and their data are not in it. There is one backup; a new one replaces it.
- **Write the code down.** With the vault on it is the code from **Key for files**. With the vault off each backup has a new code, which is shown **only once**. Nobody can open the backup without it.
- **Restore all from SD card** asks for the code, unless the vault is open and has the same key. It replaces **all** settings, also the vault and its passphrase, and restarts. The touch calibration of the board stays, and the time of the dead man's switch starts again.
- Do not unplug the board meanwhile. If the power fails, the settings are half replaced: the next start deletes them and says so. Then restore again.
- **Quick save** and **Quick restore** keep a copy without Wi-Fi networks and passwords on the board itself.
- **Self-destruct** erases the backup too, if the card is in the board.

## When something is wrong

- **Colors are wrong** (like a photo negative, or red and blue changed over): tap **Settings > Screen > Screen colors** until they are right.
- **Touch is off:** hold **BOOT** for 8 seconds while the launcher runs to calibrate. Until then, BOOT alone can control every screen: hold it for one second.
- **The launcher does not start well:** press **RESET**, release it, then press **BOOT** while the eye shows. This opens the **Start menu**: OverSeer, the installed app, or **Recovery**, which offers rollback and the launcher backup from the SD card (`/launcher`). Without the start animation, hold BOOT right after you release RESET. Never hold BOOT while you press RESET or connect the power: that starts the chip's USB download mode, and the screen stays dark until the next RESET.
- **OverSeer crashed:** Home says so at the next start. **Settings > System > Last crash** shows the reason, and the SD card has a list in `/overseer/crash.txt`. If you report a problem, send this text: it holds no passwords.
- **The SD card does not work, or shows strange names:** **Settings > Security > Format SD card**. This erases **everything** on the card and cannot be undone. Tap twice; a large card takes up to a minute. It works only at the board, not from the web page.
- **Recovery says `The settings cannot be read`:** try **Restart** first. **Erase settings** deletes all settings, saved networks, the vault and the lock code. Apps stay.
- **"SD card needed" after RESET:** a large app is in flash and OverSeer is on the card. Insert the card, or press **BOOT** to start the app again.
- **Wipe device** (Security) erases settings, Wi-Fi, keys, the launcher's files, and the installed app with its data. The launcher and the SD card stay.
