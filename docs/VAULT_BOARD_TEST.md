# Secrets vault: checklist for the real board

Done so far, on 2026-12-24 with a build that had test commands in place of the touch screen: turning it on and off, a restart, a wrong and the right passphrase. 2000 rounds took 228 ms, so the lower limit of 20,000 rounds applies, and opening the vault takes about 2.3 s. In the same way: encrypting and decrypting files up to 3 MB, cancelling, a power cut meanwhile, another key, a changed file, saving and restoring app data, and opening a file from the board with `scripts/open_files.py`. The boxes below are still open, because they need the real screens. Use the `ESP32-2432S024R`. Replace `COM3` with the port of the board.

## Before
- [ ] Write down which app is installed (boot log line `alt=ota_1(...)`) and save its data. Install it again at the end.
- [ ] Back up the whole flash: `esptool --port COM3 --baud 460800 read_flash 0 0x400000 before_all.bin`. This file holds your real passwords: keep it private and delete it later.
- [ ] Flash the new launcher. **With the vault off everything must work as before:** Wi-Fi joins, hotspot, web page with the same certificate and PIN, app start, autostart.

## 1. The password is gone from the flash
- [ ] Use a hotspot or guest network with the password `VaultTest-7391-Zebra`. Save it on the board and connect.
- [ ] Save a second network with the password `VaultOld-2846-Koala`, then forget it. The next restart overwrites it.
- [ ] Search with `python scripts/check_board.py --port COM3 --firmware <the firmware.bin you flashed> --bootloader <its bootloader.bin> --find`. It asks for the texts and says how often it found them. The launcher and the bootloader must be **OK**. By hand it works like this:
  ```
  esptool --port COM3 --baud 460800 read_flash 0 0x400000 dump1.bin
  python -c "import sys;d=open(sys.argv[1],'rb').read();[print(w,d.count(w)) for w in (b'VaultTest-7391-Zebra',b'VaultOld-2846-Koala')]" dump1.bin
  ```
  Expected: the first password is found, at least once. Without that the test proves nothing.
- [ ] **Settings > Security > Secrets vault > Turn on.** Write down the six words. Read the messages. Type one word wrong first: it goes back to the words.
- [ ] The board restarts and asks for the passphrase. The log has `Unencrypted secrets removed` and two lines `Old entries in ...`.
- [ ] Dump again as `dump2.bin` and search. Expected: **0 for both**. Search in the same way for the hotspot password and the web PIN. A six-digit PIN can also appear by chance.
- [ ] Enter the passphrase. Wi-Fi joins by itself. Dump and search a third time: still 0.

## 2. Speed
- [ ] The log line `Key derivation: 2000 rounds took ... ms, using ...`: note both numbers.
- [ ] Time from **OK** to the open vault: about one second. If it is much longer, the lower limit of 20,000 rounds is too high for this chip. Report the numbers.

## 3. Passphrase
- [ ] Rejected: `short`, 20 digits, `aaaaaaaaaaaaaaaaaaaa`.
- [ ] Five wrong ones: wait of 60 s. RESET: the wait starts again. A sixth: 120 s.
- [ ] Cut the power directly after tapping **OK** with a wrong one: the try was counted.
- [ ] Change the passphrase. After the restart the old one fails and the new one opens. Wi-Fi, PIN and certificate are the same.

## 4. Locked
- [ ] **Skip**: apps, files and settings open. No Wi-Fi, no hotspot (look with a phone), no web page.
- [ ] While locked, change the brightness and use **Defaults**. Then enter the passphrase: all networks, the PIN and the hotspot password are still there.
- [ ] **Wi-Fi** and **Web access** lead to the passphrase.

- [ ] **System** on the web page: no **Restart** and no lock button while the vault is on, only the line that says to do it at the board.
- [ ] **Lock now**: restart, then the passphrase. The app does not start by itself.
- [ ] **Auto: 10 min**: leave the board alone for 11 minutes: locked. Again with a touch after 8 minutes: still open at minute 11. Again during a long download: it does not interrupt.

## 5. Apps
- [ ] With the vault open and Wi-Fi connected, start an app from the screen, from the web page, by autostart, and right after an install. It starts within about five seconds.
- [ ] A large app from the SD card starts as well.
- [ ] RESET back: the vault is locked.
- [ ] Autostart runs on the passphrase screen without a touch. A touch stops it.

## 6. Power cuts
Restore the vault to off before each one, with the test network saved.
- [ ] Cut the power about one second after confirming **Turn on**, again after two and after three seconds, and during the restart that follows.
- [ ] Each time: either the vault is off and everything works, or it is on and opens with the passphrase and all secrets are there. Turn-on that was finished: the search finds 0 after the next complete start.
- [ ] The same during **Turn vault off**.

## 7. SD card
- [ ] Save the data of an app to the card. **Turn on** offers to delete it. **Keep** keeps it. **Old copies > Delete** removes it.
- [ ] **Files**, tap a file, **Encrypt**: the first time the code is shown. Write it down, encrypt, decrypt: the file is the same.
- [ ] **Key for files > Enter a code** with one wrong sign: refused. With another valid code: it asks before it replaces the key.
- [ ] **Turn vault off** shows the code first.

## 8. Self-destruct timer (nothing of value on board or card!)
- [ ] Set the timer to 1 day with **erase**, lock the vault, keep the board switched on without the passphrase until the time is over. Expected: it **locks** and erases nothing.
- [ ] The code opens it again, then the passphrase works.
- [ ] After a longer time without power, entering the passphrase does not start the 15 minute countdown.

## 9. Updates and going back
- [ ] Install a launcher update with the vault on. After the restart the new version stays, also without the passphrase. The vault opens.
- [ ] Restore a launcher copy from before the vault: the warning **Older launcher** appears and nothing has changed. **Turn off** leads to the passphrase. **Go on** starts the old version. Pull the SD card out once after **Go on**: it fails, and the next try warns again. Update again: the vault opens with everything in it.
- [ ] Change one byte of the `firmware.bin` copy and run `check_board.py` with it: **WRONG**.
- [ ] **Turn vault off**: needs the passphrase, shows the warning, and Wi-Fi works after a restart without a passphrase.
- [ ] **Wipe device** with a locked vault: the board starts like a new one.

## 10. With the vault off
- [ ] Save a network with the password `VaultOld-2846-Koala`, forget it, restart, and search the flash: **0**.
- [ ] Five wrong PINs on a phone: it has to wait, and the PC still signs in.
- [ ] Flash two builds with the same version, one after the other: both copies are in `/launcher`.

## After
- [ ] Put the first app back, delete the dumps, and change the test password.
