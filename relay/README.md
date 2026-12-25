# OverSeer relay

Connects the web page with a board that is somewhere else. What it does and how safe it is: [docs/REMOTE_ACCESS.md](../docs/REMOTE_ACCESS.md#relay).

It passes encrypted messages between one board and one browser and hands out the page. It has no accounts, stores nothing and writes no log. It needs HTTPS towards the internet, because browsers encrypt only on such pages and the board checks the certificate.

## On a server of your own

Node 18 or newer, nothing else to install. Copy `server.mjs` and `page.html`.

With a certificate, for example from Let's Encrypt:

```text
node server.mjs --port 443 --cert fullchain.pem --key privkey.pem
```

Behind a web server that has HTTPS already, such as Caddy:

```text
node server.mjs --port 8787 --host 127.0.0.1
```

```text
relay.example.org {
    reverse_proxy 127.0.0.1:8787
}
```

A proxy hides the addresses of the visitors, so the limit of 20 connections for each address does not work behind one. Up to 200 boards share one relay.

## On Cloudflare

Written for it, but **not tried yet**. You need an account and [Wrangler](https://developers.cloudflare.com/workers/wrangler/). In this folder:

```text
npx wrangler deploy
```

It prints the address of the relay. Check the limits of your plan: the live screen sends many small messages.

## At home, to try it

```text
node server.mjs
```

On the board, enter `ws://` with the address of the computer and `:8787`. On the computer itself, open `http://localhost:8787` and paste the link. On other devices, open the file `page.html`.

## Files

| File | |
| :--- | :--- |
| `server.mjs` | The relay for Node |
| `worker.js`, `wrangler.toml` | The same for Cloudflare |
| `page.js` | The browser's side of the messages. The board's side is `firmware/core/network_manager/relay.c` |
| `start.js` | The part of the page that asks for the link |
| `page.html` | Made by `scripts/build_web_page.py` from the board's page and the two files above. Do not edit |

Test: `node tests/test_relay.mjs`
