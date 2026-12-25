# Remote access

Open the board's web page from anywhere, or connect two boards with each other. No way here puts the board's own page on the public internet.

| Way | You need |
| :--- | :--- |
| [Tunnel in the board](#tunnel-in-the-board) | A WireGuard server: many routers have one, or a small rented server |
| [Relay](#relay) | A small program on a server of your own, or a Cloudflare account. No router setting, and any browser can use it |
| [Bridge on a computer](#bridge-on-a-computer) | A computer at home that stays on |
| [From one board to another](#from-one-board-to-another) | Two boards with OverSeer that reach each other |

## Tunnel in the board

The board itself joins your private network with [WireGuard](https://www.wireguard.com). Browser, phone and other boards in this network reach it, wherever they are.

1. On your WireGuard server, make a new device and save its `.conf` file. It must have a pre-made private key, an IPv4 address and an `Endpoint`. Many routers call this **VPN > WireGuard > Add device**.
2. On the board's web page, open **Wi-Fi > Access from outside**, paste the text of the file and tap **Save**. On a board without a screen, `vpn set` over USB does the same.
3. After some seconds the page says that the tunnel is up, and shows the address. Set your own PIN first: the random one changes with every restart.
4. Join the same network with your phone or laptop, and open `https://` and that address. The certificate is the same as at home.

- The server must let its devices talk to each other. With `wg-quick` on Linux, `net.ipv4.ip_forward=1` and forwarding between the peers are needed. A router usually does it by itself.
- Give the board a file of its own. Two devices with the same key throw each other out.
- The board opens the way from the inside, so its router needs no open port. It says hello every 25 seconds, unless the file has another number.
- The board needs the time from the internet before it can call the server. After a crash it waits two minutes, so that a fault in the tunnel cannot stop you from switching it off.
- The private key is kept like your Wi-Fi password: in flash, readable with a USB cable and by every app, unless the [secrets vault](SECURITY_MODEL.md#secrets-vault) is on.
- Only the network of the file goes through the tunnel. Downloads and updates still go straight to the internet.

**State:** tested on one `ESP32-2432S024R` against a WireGuard peer written for the test: page, sign-in, files, off and on. Not tested with a real server, router or phone, and not for days.

## Relay

The board calls a relay on the internet and stays connected. Your browser calls the same relay. The relay only passes messages on: board and browser encrypt them with a key that the relay never gets. The whole web page works this way: apps, files, uploads, settings and the live screen.

1. Start a relay, see [relay/README.md](../relay/README.md).
2. On the board's web page, open **Wi-Fi > Relay**, enter the address of the relay and tap **Save**. On a board without a screen, `relay relay.example.org` over USB does the same.
3. The page shows a link. Open it on your phone or laptop, wherever you are, and enter the PIN. Set your own PIN first: the random one changes with every restart.

- **The link is a key.** Whoever has it can reach the sign-in of your board, and still needs the PIN. **Save** with the same address makes a new link and ends the old one.
- The part of the link after `#` never goes to a server. The page removes it from the address bar, and keeps it only if you tick **Keep the link in this browser**.
- **Trust in the page:** the relay cannot read the messages, but it also hands out the page. Somebody who takes over the relay could hand out a changed page that gives the key away. Use a relay of your own. To be safe from that too, open the file `relay/page.html` from your own disk and paste the link there.
- Somebody who records everything and later gets the link can read the recording. **Save** makes a new key.
- One browser at a time. The newest one wins, and the older page says so.
- All visitors through the relay count as one device for wrong PINs.
- `ws://` addresses work without a certificate, for a relay in the home network. The messages are encrypted anyway. Browsers then need the file `relay/page.html`, because a page without HTTPS cannot encrypt.
- The key is kept like your Wi-Fi password: in flash, readable with a USB cable and by every app, unless the [secrets vault](SECURITY_MODEL.md#secrets-vault) is on.

**State:** tested on one `ESP32-2432S024R` with the relay on a computer in the same network, without and with TLS: sign-in, all tabs, live screen, a file of 1.5 MB in both directions, a lost connection. A small request took about 0.05 s, a whole picture 0.3 s. Not tested over the real internet, with a phone, on Cloudflare, or for days.

## From one board to another

A board can send files to another OverSeer board and, if it has a screen, show and control the other one's screen. At home this works without anything else. From outside, both boards need the tunnel to the same server.

1. On the board you hold: **Settings > Connection > Other board**, or **Files > Another board** on its web page. Enter the address of the other board.
2. Compare the fingerprint with the one on the other board, **Settings > Connection > Web access**. The board remembers it. If another certificate shows up later, it warns.
3. Enter the PIN of the other board. It is not saved.
4. **Choose a file to send**, or **Show its screen**. Touch works as on the other board. **BOOT** ends the picture.

- A file with the same name on the other board is not replaced.
- A picture from a larger or upright screen is made smaller to fit.
- The other board needs **Web access** on. It counts wrong PINs as from a browser.
- After 15 minutes without use the board signs out.

**State:** tested on one `ESP32-2432S024R` against a computer that played the other board: file, screen in both directions, touch, wrong PIN, changed certificate. Not tested with two real boards.

## Bridge on a computer

You need a computer at home that stays on, for example a small Linux board or a PC. It must be in the same network as the board.

```text
your phone or laptop --(private network)--> computer at home --(HTTPS, checked certificate)--> board
```

### Set up

1. On the board, open **Settings > Connection > Web access**. Note the address and the `Cert` line. Set your own PIN under **Settings > Connection > Web PIN**, because the random one changes with every restart. In the router, give the board a fixed address.
2. On the computer at home, start the bridge:

   ```text
   python scripts/remote_access.py --board <address> --cert <Cert line>
   ```

   Open `http://127.0.0.1:8480` on that computer. The OverSeer page appears.
3. Install [Tailscale](https://tailscale.com) on that computer and on your phone or laptop, and sign in on both with the same account. Then, on the computer at home:

   ```text
   tailscale serve --bg 8480
   ```

   It prints an `https://` address that works only for devices in your private network.

Any other VPN into your home works as well. If it uses its own host name, start the bridge with `--name <host name>`. With a VPN that reaches the whole home network, you do not need the bridge: open the board's own address.

## Keep it safe

- **Do not open a port in the router and do not use `tailscale funnel`.** Both put the page on the public internet, where a PIN is the only lock.
- The bridge listens only on `127.0.0.1` and sends nothing when the certificate is a different one.
- The certificate changes after **Wipe device** or a self-destruct. Then start the bridge with the new fingerprint.
- Set your own PIN, and make it long. Everybody in your private network can try one.

## Limits

- While an app runs, OverSeer does not, and the page has no connection. Someone has to press RESET on the board, so think twice before you tap **Start** from far away.
- The link to the app's own web page in the "is running" box does not work through the bridge. The page of the relay does not show it.
- During downloads from the internet the board switches its web page off for a while.
