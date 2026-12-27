# Privacy

OverSeer has no account and sends no usage data. This page lists everything that leaves the board.

## On the air

| What | Default | Change it |
| :--- | :--- | :--- |
| Hardware (MAC) address | Made up. Each Wi-Fi network sees another one, and always the same one, so the router knows the board again. A board without saved networks uses a random one | **Settings > Security > Privacy > Private address** |
| Device name for the router | None | |
| Hotspot name | `OverSeer-` and four random characters, not a part of the hardware address | **Settings > Connection > Web access > Edit** |
| Names of saved networks | Not sent out. The board listens without sending, and joins only a network it hears. Exception: when a network with a hidden name is near and no saved one is found, it asks for the last saved name | |

## To the internet

| Server | When | What it sees |
| :--- | :--- | :--- |
| `pool.ntp.org` | When Wi-Fi connects, then about every hour. With **Clock from internet** off: only if a download needs the time and the board has none | Your IP address |
| `api.launcherhub.net` | When you open **Get apps**, and by itself about once a day for updates of the installed app and the apps in `/firmware` that came from this list | Your IP address, your search, which of these apps you have, the board type |
| The server with the app file, often GitHub | When you install or save an app | Your IP address, the file |
| GitHub | When you look for launcher updates, or by itself if you switched that on | Your IP address, the repository, and your token if you set one |
| Your own relay, only if you set one up | As long as Wi-Fi is on | The IP addresses of the board and of your browser, when and how much they send, and a number that stands for the board. **Not** what they send. See [Remote access](REMOTE_ACCESS.md#relay) |
| GitHub | When you use **Find files** at the board | Your IP address, your search words, the files you save, and your token if you set one |
| GitHub | By itself, if the file with OverSeer's own programs is missing on the SD card | Your IP address, the version of OverSeer |

The board calls itself `OverSeer`, without a version. If you use the app list on the web page, your browser asks LauncherHub itself. In the **Search** tab your browser also sends your search words to `api.github.com`, and GitHub sees the address of that device. With **Other sites** ticked it also asks `gitlab.com`, `archive.org`, `registry.npmjs.org` and `data.jsdelivr.com` in the same way. Untick **GitHub** and **Other sites** there to search only the app list and the SD card. The board downloads a file you choose from the site where it lies. The search of the SD card stays between your browser and the board.

## On the board

- Wi-Fi passwords, the web PIN and the keys are in flash, which is **not encrypted**. Anyone who holds the board can read them.
- The settings backup holds no Wi-Fi networks. The launcher removes them from backups of older versions at the next start.
- Logs and the report have no network names and no IP addresses. **Settings > Security > Privacy > Clear logs** deletes them.
- **Settings > Security > Wipe device** erases everything, also the secret that the made-up addresses come from.

The app monitor sends the picture of a running app over the USB cable, to whoever holds the other end. `scripts/app_screen.py` keeps it on that computer, unless you start it with `--lan`: then it goes through your network, encrypted with the key in the address, to devices that have that address. With **Apps: Touch** on, they can also use the app.

Installed apps are separate programs. None of this applies to them while they run.
