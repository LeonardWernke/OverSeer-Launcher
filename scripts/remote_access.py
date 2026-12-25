"""Remote access to the web page of an OverSeer board, without opening a port in the router.

    python remote_access.py --board 192.0.2.10 --cert AB:CD:EF:01:23:45:67:89

Runs on a computer in the same network as the board (Python 3.9 or newer, no packages) and offers
the page at http://127.0.0.1:8480. Only this computer can reach that address. A private network
such as Tailscale then makes it available to your own devices, see docs/REMOTE_ACCESS.md.

--cert is the fingerprint on the board's screen under Settings > Connection > Web access. The connection is
refused when the board shows another certificate, so nobody in between can read the PIN.
"""
from __future__ import annotations

import argparse
import hashlib
import hmac
import http.client
import ipaddress
import socket
import ssl
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

BLOCK = 16384
MAX_BODY = 8 * 1024 * 1024
# Only what the page needs goes through. Everything else stays here.
TO_BOARD = ("content-type", "x-rlp-token", "x-rlp-csrf", "accept")
TO_BROWSER = ("content-type", "content-encoding", "content-disposition", "content-security-policy",
              "cache-control", "x-content-type-options", "x-frame-options", "referrer-policy")


def parse_cert(text: str) -> bytes:
    """The first 8 bytes of the certificate's SHA-256, or more of it."""
    raw = bytes.fromhex(text.replace(":", "").replace(" ", ""))
    if not 8 <= len(raw) <= 32:
        raise ValueError("the fingerprint needs at least 8 bytes")
    return raw


def host_ok(host: str, extra: str) -> bool:
    """A foreign name that points to this computer (DNS rebinding) must not reach the board."""
    name = host.rsplit(":", 1)[0].lower().rstrip(".")
    return name in ("127.0.0.1", "localhost") or name.endswith(".ts.net") or (extra != "" and name == extra.lower())


class WrongBoard(Exception):
    pass


class BoardConnection(http.client.HTTPSConnection):
    """HTTPS with a self-signed certificate that must match the fingerprint."""

    def __init__(self, host: str, port: int, pin: bytes, timeout: float):
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE  # Checked by fingerprint in connect()
        super().__init__(host, port, timeout=timeout, context=ctx)
        self._pin = pin

    def connect(self) -> None:
        super().connect()
        have = hashlib.sha256(self.sock.getpeercert(binary_form=True) or b"").digest()
        if not hmac.compare_digest(have[: len(self._pin)], self._pin):
            self.close()
            raise WrongBoard()


class Bridge(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, listen, board: str, port: int, pin: bytes, name: str = ""):
        self.name = name
        self.board, self.port, self.pin = board, port, pin
        self.one = threading.Lock()  # The board has memory for one request at a time
        super().__init__(listen, Handler)


class Handler(BaseHTTPRequestHandler):
    server: Bridge
    server_version = "OverSeer-bridge"
    sys_version = ""
    timeout = 60

    def _fail(self, code: int, text: str) -> None:
        self.close_connection = True
        body = text.encode()
        self.send_response(code)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _relay(self) -> None:
        # A page of another site must not use the bridge through the browser of the user.
        if self.headers.get("Sec-Fetch-Site", "same-origin") not in ("same-origin", "none"):
            return self._fail(403, "Open this address directly.")
        if not host_ok(self.headers.get("Host", ""), self.server.name):
            return self._fail(403, "Unknown name. Start the bridge with --name for your own one.")
        if not self.path.startswith("/") or self.headers.get("Transfer-Encoding"):
            return self._fail(400, "Bad request")
        try:
            left = int(self.headers.get("Content-Length") or 0)
        except ValueError:
            left = -1
        if not 0 <= left <= MAX_BODY:
            return self._fail(413, "Too large")
        started = False
        with self.server.one:
            con = BoardConnection(self.server.board, self.server.port, self.server.pin, 60)
            try:
                con.putrequest(self.command, self.path, skip_accept_encoding=True)
                for k in TO_BOARD:
                    if self.headers.get(k):
                        con.putheader(k, self.headers[k])
                if self.command == "POST":
                    con.putheader("Content-Length", str(left))
                con.putheader("Connection", "close")
                con.endheaders()
                while left > 0:
                    part = self.rfile.read(min(BLOCK, left))
                    if not part:
                        raise OSError("browser stopped sending")
                    con.send(part)
                    left -= len(part)
                res = con.getresponse()
                self.close_connection = True
                self.send_response(res.status)
                started = True
                for k in TO_BROWSER:
                    if res.getheader(k):
                        self.send_header(k, res.getheader(k))
                if res.getheader("Content-Length"):
                    self.send_header("Content-Length", res.getheader("Content-Length"))
                self.send_header("Connection", "close")
                self.end_headers()
                while part := res.read(BLOCK):
                    self.wfile.write(part)
            except WrongBoard:
                print("The certificate does not match --cert. Nothing was sent.", file=sys.stderr)
                self._fail(502, "The board shows another certificate. Compare it with the screen.")
            except (OSError, http.client.HTTPException):
                if not started:
                    self._fail(502, "No answer from the board.")
            finally:
                con.close()

    do_GET = do_POST = _relay

    def log_message(self, fmt: str, *args) -> None:
        pass  # Addresses can hold file names


def main() -> int:
    ap = argparse.ArgumentParser(description="Bridge to an OverSeer board for remote access")
    ap.add_argument("--board", required=True, help="IPv4 address of the board")
    ap.add_argument("--cert", required=True, help="Fingerprint from Settings > Connection > Web access")
    ap.add_argument("--port", type=int, default=8480, help="Port on this computer (default 8480)")
    ap.add_argument("--name", default="", help="Host name of your own reverse proxy or VPN, if it is not *.ts.net")
    a = ap.parse_args()
    try:
        board = str(ipaddress.IPv4Address(a.board))
        pin = parse_cert(a.cert)
    except ValueError as e:
        ap.error(str(e))
    try:
        srv = Bridge(("127.0.0.1", a.port), board, 443, pin, a.name)
    except (OSError, socket.error) as e:
        print(f"Cannot use port {a.port}: {e}", file=sys.stderr)
        return 1
    print(f"OverSeer: http://127.0.0.1:{a.port}   (Ctrl+C ends it)")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
