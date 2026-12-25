// Everything the tabs show. Facts come from FEATURES.md, USER_MANUAL.md and KNOWN_ISSUES.md in docs/: change them there first.

export const THEMES = [ // k_presets in firmware/ui/app_ui.c
  { name: "Dark", bg: "#0B0F14", sf: "#151C26", ac: "#22D3EE", tx: "#F1F5F9", mu: "#94A3B8", bd: "#2B3748", on: "#0B0F14" },
  { name: "Light", bg: "#F1F5F9", sf: "#FFFFFF", ac: "#0369A1", tx: "#0F172A", mu: "#475569", bd: "#CBD5E1", on: "#FFFFFF" },
  { name: "Amber", bg: "#120D06", sf: "#20180B", ac: "#F59E0B", tx: "#FEF3C7", mu: "#D6B485", bd: "#4A371C", on: "#120D06" },
  { name: "High contrast", bg: "#000000", sf: "#0A0A0A", ac: "#FFFF00", tx: "#FFFFFF", mu: "#D4D4D8", bd: "#FFFFFF", on: "#000000" },
];


// One firmware for each chip. The launcher finds out which of these boards it runs on.
export const BUILDS = { "ESP32": "cyd_2432s024r_phase1", "ESP32-S3": "esp32s3" };
export const HEADLESS = { "ESP32": "headless", "ESP32-S3": "headless_s3" }; // For boards without a screen
export const BOARDS = [
  { name: "ESP32-2432S024R", also: "2432W328R", inch: "2.4\"", lcd: "ILI9341, 320 x 240", touch: "Resistive (XPT2046)", tested: true },
  { name: "ESP32-2432S028R", also: "one USB socket", inch: "2.8\"", lcd: "ILI9341, 320 x 240", touch: "Resistive (XPT2046)" },
  { name: "ESP32-2432S028R", also: "two USB sockets", inch: "2.8\"", lcd: "ILI9341, 320 x 240, inverted", touch: "Resistive (XPT2046)", usb: 2 },
  { name: "ESP32-2432W328C", also: "2432S024C", inch: "2.8\" / 2.4\"", lcd: "ILI9341, 320 x 240", touch: "Capacitive (CST816, CST820)" },
  { name: "ESP32-2432S032R", inch: "3.2\"", lcd: "ST7789, 320 x 240", touch: "Resistive (XPT2046)" },
  { name: "ESP32-2432S032C", inch: "3.2\"", lcd: "ST7789, 320 x 240", touch: "Capacitive (GT911)" },
  { name: "ESP32-3248S035R", inch: "3.5\"", lcd: "ST7796, 480 x 320", touch: "Resistive (XPT2046)", big: true },
  { name: "ESP32-3248S035C", inch: "3.5\"", lcd: "ST7796, 480 x 320", touch: "Capacitive (GT911)", big: true },
  { name: "LCDWIKI ES3C28P", inch: "2.8\"", lcd: "ILI9341, 320 x 240", touch: "Capacitive (FT6336)", s3: true },
  { name: "LilyGO T-Deck", also: "with keyboard and trackball", inch: "2.8\"", lcd: "ST7789, 320 x 240", touch: "Capacitive (GT911)", s3: true, keys: true },
];

export const GROUPS = ["Apps", "Screen", "Network", "Safety", "Privacy", "Comfort"];
// state: ok = tested on the ESP32-2432S024R, part = tried in part, new = not tested on a board yet
export const FEATURES = [
  { g: "Apps", t: "Get apps", s: "Browse a list of apps and install over Wi-Fi.", state: "ok", doc: "USER_MANUAL.md#screens",
    d: ["On the ESP32-2432S024R the list opens on Picks: apps with a build for this board. Popular, Name and New show the LauncherHub list.", "Install writes to flash. Save keeps the file on the SD card, so you can switch to it later.", "Nobody checks these apps. An app has full access to the board, so unsigned apps stay off until you allow them at the screen."] },
  { g: "Apps", t: "Background downloads", s: "Queue up to 8 apps. They go on after a restart.", state: "ok", doc: "USER_MANUAL.md",
    d: ["The list lives on the SD card. A half file goes on where it stopped, if the server still has the same one.", "Installing or starting an app pauses the downloads. They continue later."] },
  { g: "Apps", t: "App switcher", s: "Swap to another app in about 10 to 20 seconds, with its data.", state: "ok", doc: "USER_MANUAL.md#screens",
    d: ["Installed apps stay on the SD card. Tap the play button in My apps to switch.", "The old app's data goes to the card first and returns with the app."] },
  { g: "Apps", t: "App updates", s: "Looks about once a day for newer versions of your apps.", state: "ok", doc: "USER_MANUAL.md#installed-app",
    d: ["It checks the apps on the card that came from the list. One button downloads all updates.", "You can also go back to an older version."] },
  { g: "Apps", t: "Large apps", s: "Up to 3884 KB: the app borrows the launcher's own space.", state: "ok", doc: "APPS_AND_SLOTS.md#large-apps",
    d: ["OverSeer waits on the SD card while the app runs. RESET brings it back in about 12 seconds.", "Works only on the ESP32-2432S024R, and needs an SD card. Tested with Tactility, including interrupted switches and a damaged copy."] },
  { g: "Apps", t: "App data", s: "Save, restore, clear or resize what an app stores.", state: "ok", doc: "PARTITION_LAYOUT.md#app-space",
    d: ["Apps that need SPIFFS, LittleFS or FAT get their own partition, and their own settings area.", "OverSeer rewrites the partition table for each app. If power fails meanwhile, the bootloader puts a working table back."] },
  { g: "Apps", t: "Other sources", s: "SD card, any https:// address, or a file from your browser.", doc: "USER_MANUAL.md#web-access",
    d: ["Drop a .bin file on the board's web page, or copy it to /firmware on the card.", "Plain ESP32 images only. On the ESP32-S3 boards an app must be built for the ESP32-S3."] },
  { g: "Apps", t: "File search", s: "Find apps, web pages, infrared codes, sounds and more online and on the card.", state: "new", doc: "USER_MANUAL.md#search",
    d: ["Forgives typing errors. ext:html shows one file ending, -word leaves something out.", "Tried in a browser against GitHub and a stand-in for the board, not on a board yet."] },
  { g: "Apps", t: "Files", s: "Copy, move, rename and delete on the SD card.", state: "ok", doc: "USER_MANUAL.md#screens",
    d: ["Works on the screen and in the browser. The browser can also edit small text files."] },
  { g: "Screen", t: "One firmware", s: "Finds its board by itself: touch chip, panel, light.", state: "new", doc: "HARDWARE_COMPATIBILITY.md#how-the-board-is-found",
    d: ["Eight ESP32 boards share one file, two ESP32-S3 boards another. If the panel does not say what it is, you choose the right picture once.", "The rules are tested on a computer, not on a board yet."] },
  { g: "Screen", t: "Works without touch", s: "Touch, or keyboard and trackball, or just the BOOT button.", state: "new", doc: "HARDWARE_COMPATIBILITY.md#how-the-board-is-controlled",
    d: ["With touch, the first start asks for four taps in the corners.", "The T-Deck also takes its keyboard and trackball. A board with neither uses BOOT: short for the next button, hold and let go to press, hold longer for back.", "Mouse and keyboard of a computer work on every board through the web page."] },
  { g: "Screen", t: "Live screen", s: "Use OverSeer from the browser with mouse and keyboard.", state: "ok", doc: "USER_MANUAL.md#live-screen",
    d: ["Click to tap, drag to move, type into fields. Only what changed is sent.", "Passwords stay black. Some things need a finger on the board, such as allowing unsigned apps."] },
  { g: "Screen", t: "App monitor", s: "See the screen of a finished app over USB. Off by default.", state: "part", doc: "KNOWN_ISSUES.md",
    d: ["The installer adds a small program to new apps. Holding BOOT for 4 seconds then ends any app.", "For some apps the picture also comes over Wi-Fi. Tried with few apps on one board, only on the ESP32-2432S024R."] },
  { g: "Screen", t: "OverSeer Link", s: "A live screen with touch, for apps you build yourself.", state: "part", doc: "APP_LINK.md",
    d: ["One command builds an open-source app with it. The app's code does not change.", "Works with TFT_eSPI and Arduino_GFX. Tested with small test apps."] },
  { g: "Screen", t: "Display fixes", s: "Corrects pictures that lie on their side.", state: "part", doc: "USER_MANUAL.md#apps-on-their-side-or-upside-down",
    d: ["Some apps turn the picture but keep the upright size. OverSeer finds that during the install and corrects it.", "Turn new apps rotates every new app by 180 degrees. Only on the ESP32-2432S024R."] },
  { g: "Screen", t: "Display boost", s: "Finds the fastest safe speed of the display at each start.", state: "ok", doc: "USER_MANUAL.md#apps-on-their-side-or-upside-down",
    d: ["136 instead of 115 pictures a second on the ESP32-2432S024R.", "After a crash everything runs at the standard speed. You can switch it off."] },
  { g: "Network", t: "Web page", s: "Manage everything from a browser. Always HTTPS, always a PIN.", state: "part", doc: "USER_MANUAL.md#web-access",
    d: ["Over your Wi-Fi or the board's own hotspot.", "The board makes its own certificate, so the browser warns. Compare the fingerprint with the one on the screen.", "The HTTPS page and its PIN lock are tested. Most actions after sign-in are not tested on a board yet."] },
  { g: "Network", t: "Hotspot", s: "The board's own network, with your name and password.", state: "new", doc: "USER_MANUAL.md#web-access",
    d: ["Choose name and password, or hide it. A device joining it has not been tested yet."] },
  { g: "Network", t: "Remote access", s: "Reach the page from outside, without an open router port.", doc: "REMOTE_ACCESS.md", state: "part",
    d: ["The board joins your private network itself with WireGuard, or calls a relay of your own that any browser can reach. A small bridge on a computer at home works too.", "The relay cannot read what it passes on.", "The tunnel was tested with a peer written for the test, the relay only in the home network."] },
  { g: "Network", t: "Other board", s: "Send files to another board, see and control its screen.", state: "part", doc: "REMOTE_ACCESS.md#from-one-board-to-another",
    d: ["At home, or through the tunnel from anywhere. Compare the fingerprint once, then enter its PIN.", "Tested with a computer in the place of the other board, not with two boards yet."] },
  { g: "Network", t: "Boards without a screen", s: "A version for a plain ESP32, used from the browser.", state: "part", doc: "HEADLESS.md",
    d: ["Tick The board has no screen when you install. Wi-Fi and PIN are then set up over the USB cable.", "Tried on one ESP32 board. The version for the ESP32-S3 was not started yet."] },
  { g: "Safety", t: "RESET returns", s: "RESET brings you back, whatever the app does with the screen.", state: "ok", doc: "USER_MANUAL.md#start-up",
    d: ["The bootloader selects the launcher again before the app can start.", "Prefer to stay in the app? Set RESET to Stay in app. RESET, then BOOT while the light is green, still leads back."] },
  { g: "Safety", t: "Crash guard", s: "An app that crashes again and again lands you back in OverSeer.", doc: "BOOT_ARCHITECTURE.md",
    d: ["After four quick restarts the board returns to the launcher.", "The bootloader also repairs a damaged partition table."] },
  { g: "Safety", t: "Safe updates", s: "A bad launcher update rolls back by itself.", state: "part", doc: "KEY_PROVISIONING.md",
    d: ["With your key approved, only signed updates install. Without a key the board warns first.", "An update without a key was tested over Wi-Fi. A signed one on the new flash layout was not."] },
  { g: "Safety", t: "Radio switches", s: "Keep new apps from starting Wi-Fi or Bluetooth.", state: "part", doc: "KNOWN_ISSUES.md",
    d: ["Stops apps that start the radio the normal way. An app written to get around it still can.", "Another switch keeps the colored light off in every app. Tested with one app, only on the ESP32-2432S024R."] },
  { g: "Safety", t: "Lock", s: "The board stays locked after a restart until your code is entered.", state: "ok", doc: "USER_MANUAL.md#lock",
    d: ["Lock when dark locks only the screen when the display goes dark.", "It protects OverSeer, not the chip. Someone with a USB cable can still read or replace what is on it."] },
  { g: "Privacy", t: "Self-destruct", s: "Erase the board from the web page, or when you do not check in.", state: "new", doc: "USER_MANUAL.md#self-destruct",
    d: ["Off until you set a code at the screen. There is no way back after it ran.", "The dead man's switch can lock instead of erase. A real self-destruct has not been tested on a board."] },
  { g: "Privacy", t: "Secrets vault", s: "Encrypts saved passwords and keys with a passphrase.", state: "new", doc: "USER_MANUAL.md#secrets-vault",
    d: ["Without it, saved passwords are readable for anyone with a USB cable and for every app.", "Nobody can recover a forgotten passphrase. Checked on the PC, not on a board yet."] },
  { g: "Privacy", t: "No tracking", s: "No account. Another hardware address in each network.", doc: "PRIVACY.md",
    d: ["The privacy page lists every server the board talks to, when, and what it sees."] },
  { g: "Comfort", t: "ASCII eye", s: "Watches while OverSeer starts, and when the board idles.", state: "ok", doc: "USER_MANUAL.md#apps-on-their-side-or-upside-down",
    d: ["Pick a dim eye or a dark screen for idle times. The start animation can be switched off."] },
  { g: "Comfort", t: "Clock", s: "A large ASCII clock with time zones and summer time.", doc: "USER_MANUAL.md#clock",
    d: ["The board has no clock battery, so it needs Wi-Fi to get the time after a power cut."] },
  { g: "Comfort", t: "Themes", s: "Dark, Light, Amber and High contrast. Upright picture and large buttons.", doc: "USER_MANUAL.md#screens",
    d: ["The four themes at the top of this page are the ones on the board."], action: "theme" },
  { g: "Comfort", t: "Autostart", s: "Start the installed app a few seconds after power-on.", doc: "USER_MANUAL.md#start-up",
    d: ["Any touch stops the countdown."] },
];

export const SCENES = [
  { t: "Press RESET in an app", s: [["RESET", "The chip starts again. Whatever the app was doing is over."], ["Bootloader", "It sees that an app is selected, and selects the launcher instead."], ["Launcher", "OverSeer starts from its own slot. The app stays installed next to it."], ["Home", "One tap on Start and the app runs again."]] },
  { t: "The app keeps crashing", s: [["Crash", "The app restarts by itself."], ["Bootloader", "It counts quick restarts."], ["Fourth time", "It stops trying the app and selects the launcher."], ["Home", "You are back, and can update or remove the app."]] },
  { t: "Power fails during an install", s: [["Plan", "The new layout is stored in the settings first."], ["Power cut", "The partition table is only half written."], ["Bootloader", "It checks the table at every start, finds the damage and writes the default one."], ["Launcher", "It compares the table with the stored plan and finishes the change."]] },
  { t: "A launcher update is broken", s: [["Trial", "The new launcher starts from the app space. The old one is untouched."], ["Health check", "Flash, partitions, settings and memory are checked without any network."], ["Rollback", "If the check fails, the old launcher starts again."], ["Home", "Only a healthy update moves to the launcher's slot."]] },
  { t: "Start a large app", s: [["Card", "OverSeer has a copy of itself on the SD card."], ["Loader", "A small program writes the app over the launcher and reads it back."], ["App", "It has up to 3884 KB with its data."], ["RESET", "The loader puts OverSeer back in about 12 seconds."]] },
];

export const FAQ = [
  ["The port list is empty", "Try another USB cable: many only charge. Most of these boards need the CH340 driver. On Linux your user must be in the group dialout."],
  ["Connecting fails", "Close every other program that uses the port, such as a serial monitor. Then hold BOOT on the board, click Connect again, and release BOOT when it connects."],
  ["Writing stops halfway", "Choose a slower speed under Options, and use another cable or USB socket. Then install again: a half-written board is not damaged."],
  ["Wrong colors after the install", "On the board: Settings > Screen > Screen colors. If the picture stays white or black, you probably chose another board type."],
  ["Touch is off", "Hold BOOT for 8 seconds while OverSeer runs and tap the four corners again."],
  ["Can I go back?", "Yes, with the backup from step 1, or with the original firmware of your board. OverSeer changes nothing that cannot be undone."],
];
