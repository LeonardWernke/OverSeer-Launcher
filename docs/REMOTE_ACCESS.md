# Remote access

Open the board's web page from anywhere, without opening a port in the router.

You need a computer at home that stays on, for example a small Linux board or a PC. It must be in the same network as the board.

```text
your phone or laptop --(private network)--> computer at home --(HTTPS, checked certificate)--> board
```

## Set up

1. On the board, open **Settings > Web access**. Note the address and the `Cert` line. Set your own PIN under **Settings > Advanced > Web PIN**, because the random one changes with every restart. In the router, give the board a fixed address.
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

- **Do not open a port in the router and do not use `tailscale funnel`.** Both put the page on the public internet, where a 6-digit PIN is the only lock.
- The bridge listens only on `127.0.0.1` and sends nothing when the certificate is a different one.
- The certificate changes after **Wipe device** or a self-destruct. Then start the bridge with the new fingerprint.

## Limits

- While an app runs, OverSeer does not, and the page has no connection. Someone has to press RESET on the board, so think twice before you tap **Start** from far away.
- The link to the app's own web page in the "is running" box does not work through the bridge.
- During downloads from the internet the board switches its web page off for a while.
