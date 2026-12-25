"""Shows the screen of the app that runs on the board in any browser, also on a phone.

    pip install pyserial
    python app_screen.py --port COM5
    python app_screen.py --port /dev/ttyUSB0 --lan

Reads the picture over the USB cable (921600 baud) and offers it as a web page. The app must have been
installed with "Apps: monitor" on. Without --lan only this computer can open the page. With --lan every
device in the network can, if it has the address with its key. The picture and the commands are encrypted
with that key, as app_net/module.c describes. The page itself is not: somebody who can change what the
network carries could send another page.

Python 3.9 or newer. The protocol is described in monitor/monitor.c.
"""
from __future__ import annotations

import argparse
import hmac
import secrets
import socket
import struct
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlsplit

PAGE = Path(__file__).resolve().parents[1] / "tools" / "app_screen.html"
BAUD = 921600
MAX_DATA = 1000
MAX_VIEWERS = 8
PIECE = 512
KEYS = (b"a", b"w", b"u", b"f", b"x")
STATE_ROW = -1


def cha_rounds(key: bytes, last: bytes) -> tuple[list[int], list[int]]:
    """The start and the end of the 20 rounds of ChaCha20."""
    start = list(struct.unpack("<16I", b"expand 32-byte k" + key + last))
    x = start[:]
    for _ in range(10):
        for a, b, c, d in ((0, 4, 8, 12), (1, 5, 9, 13), (2, 6, 10, 14), (3, 7, 11, 15),
                           (0, 5, 10, 15), (1, 6, 11, 12), (2, 7, 8, 13), (3, 4, 9, 14)):
            for p, q, r, n in ((a, b, d, 16), (c, d, b, 12), (a, b, d, 8), (c, d, b, 7)):
                x[p] = (x[p] + x[q]) & 0xFFFFFFFF
                v = x[r] ^ x[p]
                x[r] = (v << n | v >> (32 - n)) & 0xFFFFFFFF
    return start, x


def session_key(key: str, salt: bytes) -> bytes:
    """HChaCha20: a key for one session from the key of the address and 16 random bytes."""
    _, x = cha_rounds(key.encode().ljust(32, b"\0"), salt)
    return struct.pack("<8I", *x[:4], *x[12:])


def seal_slow(key: bytes, nonce: bytes, data: bytes) -> bytes:
    """ChaCha20-Poly1305 (RFC 8439) without additional data: the encrypted bytes and their tag."""
    def block(n: int) -> bytes:
        start, x = cha_rounds(key, struct.pack("<I", n) + nonce)
        return struct.pack("<16I", *((a + b) & 0xFFFFFFFF for a, b in zip(start, x)))
    size = len(data)
    pad = b"".join(block(1 + i) for i in range((size + 63) // 64))[:size]
    out = (int.from_bytes(data, "little") ^ int.from_bytes(pad, "little")).to_bytes(size, "little")
    first, h = block(0), 0
    r = int.from_bytes(first[:16], "little") & 0x0FFFFFFC0FFFFFFC0FFFFFFC0FFFFFFF
    text = out + bytes(-size % 16) + struct.pack("<QQ", 0, size)
    for i in range(0, len(text), 16):
        h = (h + int.from_bytes(text[i:i + 16] + b"\1", "little")) * r % ((1 << 130) - 5)
    return out + ((h + int.from_bytes(first[16:32], "little")) % (1 << 128)).to_bytes(16, "little")


try:  # Faster, if it is there: it comes with esptool
    from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305

    def seal(key: bytes, nonce: bytes, data: bytes) -> bytes:
        return ChaCha20Poly1305(key).encrypt(nonce, data, None)
except ImportError:
    seal = seal_slow


def proof(key: bytes, number: int, letter: bytes) -> str:
    """The header X-Key: a number, one encrypted letter (or four bytes with a position) and their tag."""
    n = struct.pack("<I", number)
    return (n + seal(key, struct.pack("<III", 1, number, 0), letter)).hex()


def open_proof(key: bytes, text: str) -> tuple[int, bytes]:
    """The number and the letter (or the four bytes) of a proof that was made with this key, or (-1, b"")."""
    try:
        raw = bytes.fromhex(text)
    except ValueError:
        return -1, b""
    if len(raw) not in (21, 24):
        return -1, b""
    number = struct.unpack("<I", raw[:4])[0]
    nonce, size = struct.pack("<III", 1, number, 0), len(raw) - 20
    plain = seal(key, nonce, raw[4:4 + size])[:size]  # Encrypting twice gives the text back
    if not hmac.compare_digest(seal(key, nonce, plain), raw[4:]):
        return -1, b""
    return number, plain


def allowed(keys: bytes) -> bool:
    """A letter, or 't' with a position: monitor/monitor.c."""
    if len(keys) == 1:
        return keys in KEYS
    return keys[:1] == b"t" and all(b & 0x80 for b in keys[1:])


def fletcher(data: bytes) -> tuple[int, int]:
    a = b = 0
    for x in data:
        a = (a + x) % 255
        b = (b + a) % 255
    return a, b


def split_packets(buf: bytes) -> tuple[list[bytes], bytes]:
    """All whole, correct packets, and the rest that is not complete yet."""
    out, i = [], 0
    while True:
        i = buf.find(b"\xa5", i)
        if i < 0:
            return out, b""
        if len(buf) - i < 8:
            return out, buf[i:]
        size = buf[i + 4] | buf[i + 5] << 8
        if buf[i + 1] != 0x5A or buf[i + 2] not in b"RS" or not 0 < size <= MAX_DATA:
            i += 1
            continue
        end = i + 8 + size
        if len(buf) < end:
            return out, buf[i:]
        if fletcher(buf[i + 2:end - 2]) != (buf[end - 2], buf[end - 1]):
            i += 1
            continue
        out.append(buf[i:end])
        i = end


class Picture:
    """The newest packet of every row. A slow viewer skips what is outdated and never holds up the others."""

    def __init__(self) -> None:
        self.cond = threading.Condition()
        self.rows: dict[int, tuple[int, bytes]] = {}
        self.count = 0
        self.wide = -1

    def add(self, packets: list[bytes]) -> None:
        if not packets:
            return
        with self.cond:
            for p in packets:
                row = STATE_ROW
                if p[2] == ord("R"):
                    if p[6] & 1 != self.wide:  # Turned: the old rows belong to another picture
                        self.wide = p[6] & 1
                        self.rows = {k: v for k, v in self.rows.items() if k == STATE_ROW}
                    row = p[3] | (p[6] & 2) << 7
                self.count += 1
                self.rows[row] = (self.count, p)
            self.cond.notify_all()

    def since(self, seen: int, wait: float) -> tuple[int, bytes]:
        with self.cond:
            if self.count == seen:
                self.cond.wait(wait)
            new = sorted(v for v in self.rows.values() if v[0] > seen)
            return self.count, b"".join(p for _, p in new)


class Board(threading.Thread):
    """Holds the port open, calls the app and passes its picture on."""

    def __init__(self, port: str, picture: Picture) -> None:
        super().__init__(daemon=True)
        self.port, self.picture = port, picture
        self.link = None
        self.lock = threading.Lock()

    def send(self, keys: bytes) -> bool:
        with self.lock:
            if self.link is None:
                return False
            try:
                self.link.write(keys)
                return True
            except OSError:  # pyserial's errors are OSErrors
                return False

    def run(self) -> None:
        import serial
        told = ""
        while True:
            try:
                # DTR and RTS stay equal: different ones would press RESET or BOOT
                link = serial.serial_for_url(self.port, BAUD, timeout=0.05, write_timeout=2)
            except (OSError, ValueError) as e:
                if str(e) != told:
                    told = str(e)
                    print(f"Cannot open {self.port}: {e}\nTrying again every 3 seconds.")
                time.sleep(3)
                continue
            told = ""
            print(f"{self.port} is open, calling the app...")
            try:
                self.watch(link)
            except OSError as e:
                print(f"The connection ended: {e}")
            with self.lock:
                self.link = None
            link.close()
            time.sleep(1)

    def watch(self, link) -> None:
        buf, last, kept, silent = b"", 0.0, 0.0, True
        with self.lock:
            self.link = link
        while True:
            now = time.monotonic()
            if now - last > 3:  # Nothing for 3 s: the app started again, or nobody called it yet
                if not silent:
                    print("The app went silent, calling it again...")
                silent, last = True, now
                with self.lock:
                    link.break_condition = True
                    time.sleep(0.2)
                    link.break_condition = False
                    time.sleep(0.02)
                self.send(b"f")  # Everything: the monitor may still know the last viewer
            if now - kept > 1:
                kept = now
                self.send(b"k")
            buf += link.read(max(1, min(link.in_waiting, 65536)))
            packets, buf = split_packets(buf)
            if packets:
                last = time.monotonic()
                if silent:
                    print("The app answers.")
                silent = False
                self.picture.add(packets)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server: "Server"

    def log_message(self, *args) -> None:
        pass

    def reply(self, status: int, body: bytes = b"", kind: str = "text/plain") -> None:
        self.send_response(status)
        self.common(kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def common(self, kind: str) -> None:
        self.send_header("Content-Type", kind)
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("Content-Security-Policy", "default-src 'none'; script-src 'unsafe-inline'; "
                         "style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; "
                         "base-uri 'none'; form-action 'none'")

    def proof(self) -> str:
        """In a header: another web site cannot send it."""
        text = self.headers.get("X-Key", "")
        return text if text.isascii() else ""

    def do_GET(self) -> None:
        path = urlsplit(self.path).path
        if path == "/":
            self.reply(200, self.server.page, "text/html; charset=utf-8")
        elif path == "/hello":
            self.reply(200, self.server.salt, "application/octet-stream")
        elif path != "/stream":
            self.reply(404)
        elif not (session := self.server.open_session(self.proof())):
            self.reply(403)
        elif not self.server.places.acquire(blocking=False):
            self.server.sessions.pop(session, None)
            self.reply(503)
        else:
            try:
                self.stream(session)
            except OSError:
                pass  # The viewer closed the page
            finally:
                self.server.places.release()
                self.server.sessions.pop(session, None)
                self.close_connection = True

    def stream(self, session: bytes) -> None:
        self.connection.settimeout(20)
        self.send_response(200)
        self.common("application/octet-stream")
        self.send_header("Connection", "close")
        self.end_headers()
        seen = pieces = 0
        while True:
            seen, data = self.server.picture.since(seen, 5)
            data = data or b"\0"  # The page skips it. Shows whether the viewer is still there.
            out = []
            for i in range(0, len(data), PIECE):
                part = data[i:i + PIECE]
                out += struct.pack("<H", len(part)), seal(session, struct.pack("<III", 2, pieces, 0), part)
                pieces += 1
            self.wfile.write(b"".join(out))
            time.sleep(0.03)

    def do_POST(self) -> None:
        self.close_connection = True
        if urlsplit(self.path).path != "/key":
            self.reply(404)
        elif not (key := self.server.command(self.proof())):
            self.reply(403)
        else:
            self.reply(204 if self.server.board.send(key) else 503)


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, address: tuple[str, int], board, picture: Picture, key: str) -> None:
        self.board, self.picture, self.key = board, picture, key
        self.page = PAGE.read_bytes()
        self.places = threading.BoundedSemaphore(MAX_VIEWERS)
        self.salt = secrets.token_bytes(16)
        self.sessions: dict[bytes, int] = {}  # Key of the session and the number of its last request
        self.lock = threading.Lock()
        super().__init__(address, Handler)

    def open_session(self, text: str) -> bytes:
        with self.lock:
            session = session_key(self.key, self.salt)
            number, letter = open_proof(session, text)
            if letter != b"s":
                return b""
            self.salt = secrets.token_bytes(16)  # Never the same session key again
            self.sessions[session] = number
            return session

    def command(self, text: str) -> bytes:
        with self.lock:
            for session, last in self.sessions.items():
                number, keys = open_proof(session, text)
                if keys and allowed(keys) and number > last:
                    self.sessions[session] = number
                    return keys
            return b""

    def handle_error(self, request, client_address) -> None:
        if not isinstance(sys.exc_info()[1], OSError):  # A closed page is no error
            super().handle_error(request, client_address)


def lan_address() -> str:
    """The address of this computer in the network. Nothing is sent."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        try:
            s.connect(("192.0.2.1", 9))
            return s.getsockname()[0]
        except OSError:
            return socket.gethostbyname(socket.gethostname())


def main() -> int:
    ap = argparse.ArgumentParser(description="Shows the screen of the running app in any browser.")
    ap.add_argument("--port", help="serial port of the board, such as COM5 or /dev/ttyUSB0")
    ap.add_argument("--lan", action="store_true", help="let other devices in this network watch, too")
    ap.add_argument("--http", type=int, default=8490, help="port of the web page (default 8490)")
    args = ap.parse_args()
    try:
        from serial.tools import list_ports
    except ImportError:
        print("This needs pyserial: pip install pyserial")
        return 1
    if not args.port:
        ports = list(list_ports.comports())
        print("Name the port of the board with --port:" if ports else "No serial port found. Is the board plugged in?")
        for p in ports:
            print(f"  {p.device}  {p.description}")
        return 1
    picture = Picture()
    board = Board(args.port, picture)
    key = secrets.token_urlsafe(16)
    try:
        server = Server(("0.0.0.0" if args.lan else "127.0.0.1", args.http), board, picture, key)
    except OSError as e:
        print(f"Port {args.http} cannot be used: {e}. Choose another one with --http.")
        return 1
    host = lan_address() if args.lan else "127.0.0.1"
    print(f"Open this address: http://{host}:{args.http}/#key={key}")
    if args.lan:
        print("Everybody in this network who has the address can watch and end the app, and use it if it takes touches.")
    board.start()
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
