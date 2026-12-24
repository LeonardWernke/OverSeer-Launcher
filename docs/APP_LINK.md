# Live screen for apps (OverSeer Link)

An app owns the whole chip while it runs, so OverSeer cannot show its screen. **OverSeer Link** solves this from the other side: it is built into the app. The screen of the app then appears in the browser, and you can tap and drag with the mouse. The code of the app does not change.

**It works only for apps that you build from their source code.** Finished `.bin` files cannot be changed this way.

> Tested on the `ESP32-2432S024R` with small test apps for both display libraries: every pixel read back right, and login, clicks and **Back to OverSeer** worked. The requests came from the board itself, not over Wi-Fi. The page was tested in a browser on a PC. One app from the list ([Hacker News](https://github.com/Coreymillia/Hacker-News-Top-Stories-CYD)) builds with it unchanged, but has not run on a board yet.

## Build an app with one command

You need the app's source code with a `platformio.ini`, Python, Git and [PlatformIO](https://platformio.org/). In the folder of this repository:

```
python scripts/link_app.py C:/path/to/app
python scripts/link_app.py owner/repo
```

The second form downloads the app from GitHub. The tool does not change the app's files. It says at the end which file to install with OverSeer: **Apps** on the web page, or the SD card.

- It reads display pins and touch limits from the code if they are plain numbers there.
- It stops if the app is not for the ESP32, or uses no display library that Link knows.
- `--env NAME` chooses the environment if the app has several, `--pin 1234` sets a fixed PIN, `--port` another port.
- If a library does not build, try `--platform espressif32@6.9.0`.
- Some apps run programs of their own on your PC during the build. The tool stops then and names them. Read them before you use `--allow-scripts`. Libraries can do this too, and the tool does not see it: build only apps you trust.
- Sketches for the Arduino IDE without a `platformio.ini` do not work.

## Or add it by hand

Add one line to `lib_deps` in the app's `platformio.ini`, with the path to your copy of this repository:

```ini
lib_deps =
    ...
    symlink://C:/path/to/OverSeer-Launcher/link/OverSeerLink
```

## Use it

1. Start the app. It has to join your Wi-Fi itself.
2. Open `http://<address of the board>:8088/`. After **Start** on OverSeer's web page, **Open the live screen** leads there.
3. Select **Show the PIN on the screen**, read the PIN on the board and type it.
4. Click or drag on the picture. **Back to OverSeer** stops the app and starts OverSeer. The button **Over Wi-Fi** on OverSeer's page leads here and asks for that right after the PIN.

## What works

| App uses | Picture | Mouse |
|---|---|---|
| TFT_eSPI | Yes, a full picture takes about 0.8 s | With its own `getTouch()` or XPT2046_Touchscreen |
| Arduino_GFX ("GFX Library for Arduino") with an ILI9341 | Yes, a full picture takes about 0.6 s | With XPT2046_Touchscreen |
| LovyanGFX, LVGL without one of the two above, ESP-IDF without Arduino | No | No |

- It costs about 61 KB of flash and 3 KB of memory, and more while a page is open. Apps that do not use Wi-Fi yet get much larger.
- The app gets slower while a page is open. The picture is sent between two rounds of `loop()` and during `delay()`.
- While `setup()` runs, for example a Wi-Fi setup page, there is no picture.
- Apps that draw from another task than `loop()` can show errors on the display. Do not use it with them.
- Keys are only for apps that ask for them with `overseerLinkKey()`.
- Displays other than the ILI9341 may show wrong colours or nothing.

## Settings

Optional, as `build_flags`:

| Flag | Meaning |
|---|---|
| `-DOVERSEER_LINK_PIN='"123456"'` | Fixed PIN, up to 12 characters. Without it there is a new one at each start |
| `-DOVERSEER_LINK_PORT=8088` | Port of the page |
| `-DOVERSEER_LINK_SSID='"..."' -DOVERSEER_LINK_PASS='"..."'` | Joins a Wi-Fi network for apps that do not. The password is then readable in the `.bin` file: do not share that file |
| `-DOVERSEER_LINK_RAW_X0=200` and `_X1`, `_Y0`, `_Y1` | Touch values at the edges, when clicks land in the wrong place. Take the numbers from the `map()` lines of the app |
| `-DLINK_PIN_SCLK=14` and `_MOSI`, `_MISO`, `_CS`, `_DC` | Display pins for apps with Arduino_GFX. Set all five |

## Security

- The page uses plain HTTP: someone in the same Wi-Fi who records the traffic can see the PIN and the picture. Use it only in your own network, and do not open the port to the internet.
- Every picture and every click needs the PIN. After 5 wrong tries it waits 1 minute, then longer each time.
- Everything on the app's screen is shown, also passwords and codes. OverSeer's lock does not cover a running app.
