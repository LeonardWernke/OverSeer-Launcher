# Roadmap

## What OverSeer should be
**A launcher that always brings you back, looks the same everywhere, and works from anywhere without trusting anyone in between.** New work is measured by these three:

| Promise | Done | Missing |
| :--- | :--- | :--- |
| **Always brings you back** | RESET or BOOT ends every app, updates roll back by themselves, Recovery, copies on the card | A signed update on every kind of board, tried for real |
| **Looks the same everywhere** | One set of colors and texts for the board, the web page and the installer. The same functions with and without a screen | Trials on boards other than the `ESP32-2432S024R` |
| **Works from anywhere, trusting nobody** | HTTPS at home, WireGuard, a relay that cannot read along, encrypted pictures of apps, the secrets vault | A relay that ran for weeks. The page of the board only through a tunnel or relay, with port 443 at home off, as a choice |

What is done is in [CHANGELOG.md](CHANGELOG.md). Open problems are in [KNOWN_ISSUES.md](KNOWN_ISSUES.md).

## Still to test on a board (2.5.0)
- The rest of the [secrets vault checklist](VAULT_BOARD_TEST.md).
- Restoring a launcher copy, and automatic copies of two builds with the same version.
- The PIN lock with two devices, and that the next start overwrites a forgotten network.
- The picture of an app over Wi-Fi while a second device connects.
- Test the download list, the updates in **My apps** and the upright picture by touch.
- Test the new switches of the web page on a board.
- A signed launcher update from 2.1.1.
- A full self-destruct with **Erase whole SD card**.
- **Disable after erase**, and the dead man's switch that locks.
- OverSeer Link in a real app, over Wi-Fi.
- The relay over the real internet, from a phone, for days, and on Cloudflare.
- WireGuard with a real server.
- Two real boards with each other.

## Wanted
- Tests on the other boards in [HARDWARE_COMPATIBILITY.md](HARDWARE_COMPATIBILITY.md).

## Ideas, not promised
- Rarely used pages of the launcher on the SD card. A trial with one page saved 7 KB of 1.3 MB. Three data files are there already (27 KB).
- Radio switches for each app.
- OverSeer Link for LovyanGFX.
- A "What's new" screen after an update.
- An app list from your own address.
