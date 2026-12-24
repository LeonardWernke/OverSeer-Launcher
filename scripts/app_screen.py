"""Shows the screen of the app that runs on the board in any browser, also on a phone.

    pip install pyserial
    python app_screen.py --port COM5
    python app_screen.py --port /dev/ttyUSB0 --lan

Reads the picture over the USB cable (921600 baud) and offers it as a web page. The app must have been
installed with "Apps: monitor" on. Without --lan only this computer can open the page. With --lan every
device in the network can, if it has the address with its key: the picture is then sent unencrypted.

Python 3.9 or newer. The protocol is described in monitor/monitor.c.
"""
from __future__ import annotations

import argparse
import hmac
import secrets
import socket
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

PAGE = Path(__file__).resolve().parents[1] / "tools" / "app_screen.html"
BAUD = 921600
MAX_DATA = 1000
MAX_VIEWERS = 8
KEYS = "awufx"
STATE_ROW = -1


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

    def allowed(self) -> bool:
        """The key is a header: another web site cannot send it, and it stands in no log."""
        return hmac.compare_digest(self.headers.get("X-Key", "").encode(), self.server.key.encode())

    def do_GET(self) -> None:
        path = urlsplit(self.path).path
        if path == "/":
            self.reply(200, self.server.page, "text/html; charset=utf-8")
        elif path != "/stream":
            self.reply(404)
        elif not self.allowed():
            self.reply(403)
        elif not self.server.places.acquire(blocking=False):
            self.reply(503)
        else:
            try:
                self.stream()
            except OSError:
                pass  # The viewer closed the page
            finally:
                self.server.places.release()
                self.close_connection = True

    def stream(self) -> None:
        self.connection.settimeout(20)
        self.send_response(200)
        self.common("application/octet-stream")
        self.send_header("Connection", "close")
        self.end_headers()
        seen = 0
        while True:
            seen, data = self.server.picture.since(seen, 5)
            if data:
                self.wfile.write(data)
            else:
                self.wfile.write(b"\0")  # The page skips it. Shows whether the viewer is still there.
            time.sleep(0.03)

    def do_POST(self) -> None:
        self.close_connection = True
        url = urlsplit(self.path)
        key = parse_qs(url.query).get("c", [""])[0]
        if not self.allowed():
            self.reply(403)
        elif url.path != "/key" or len(key) != 1 or key not in KEYS:
            self.reply(400)
        else:
            self.reply(204 if self.server.board.send(key.encode()) else 503)


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, address: tuple[str, int], board, picture: Picture, key: str) -> None:
        self.board, self.picture, self.key = board, picture, key
        self.page = PAGE.read_bytes()
        self.places = threading.BoundedSemaphore(MAX_VIEWERS)
        super().__init__(address, Handler)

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
        print("Everybody in this network who has the address can watch and end the app. It is not encrypted.")
    board.start()
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
