"""Tests scripts/app_screen.py without a board. Run: python tests/test_app_screen.py"""
import http.client
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import app_screen as a


def packet(kind: bytes, row: int, data: bytes) -> bytes:
    body = kind + bytes([row & 255, len(data) & 255, len(data) >> 8]) + data
    return b"\xa5\x5a" + body + bytes(a.fletcher(body))


def row(y: int, wide: int, colour: bytes) -> bytes:
    data = bytes([wide | (y >> 8) << 1])
    left = 320 if wide else 240
    while left:
        n = min(left, 128)
        data += bytes([n - 1]) + colour
        left -= n
    return packet(b"R", y, data)


def test_packets() -> None:
    p1, p2 = row(5, 1, b"\xa5\x5a"), packet(b"S", 0, b"\1\0\1\0")
    bad = bytearray(row(6, 1, b"\1\2"))
    bad[9] ^= 4
    stream = b"boot log\r\n\xa5\xa5" + p1 + b"\xa5\x5aR" + bytes(bad) + p2 + p1
    assert a.split_packets(stream) == ([p1, p2, p1], b"")
    got, rest = [], b""
    for i in range(len(stream)):  # Any split gives the same
        new, rest = a.split_packets(rest + stream[i:i + 1])
        got += new
    assert got == [p1, p2, p1] and rest == b""


def test_picture() -> None:
    pic = a.Picture()
    old, new, other = row(5, 1, b"\1\1"), row(5, 1, b"\2\2"), row(6, 1, b"\3\3")
    pic.add([old, other])
    seen, data = pic.since(0, 0)
    assert data == old + other
    pic.add([old, new])
    assert pic.since(seen, 0)[1] == new, "only the newest state of a row"
    assert pic.since(0, 0)[1] == other + new
    pic.add([row(300, 0, b"\4\4")])
    assert pic.since(0, 0)[1] == row(300, 0, b"\4\4"), "a turned picture starts empty"


class FakeBoard:
    def __init__(self) -> None:
        self.sent = b""

    def send(self, keys: bytes) -> bool:
        self.sent += keys
        return True


def test_server() -> None:
    pic, board = a.Picture(), FakeBoard()
    srv = a.Server(("127.0.0.1", 0), board, pic, "secret")
    threading.Thread(target=srv.serve_forever, daemon=True).start()

    def ask(method: str, path: str, key: str = "") -> http.client.HTTPResponse:
        c = http.client.HTTPConnection("127.0.0.1", srv.server_port, timeout=5)
        c.request(method, path, headers={"X-Key": key} if key else {})
        return c.getresponse()

    assert b"<canvas" in ask("GET", "/").read()
    assert ask("GET", "/stream").status == 403 and ask("GET", "/stream", "wrong").status == 403
    assert ask("POST", "/key?c=x").status == 403 and board.sent == b""
    assert ask("POST", "/key?c=x", "secret").status == 204 and board.sent == b"x"
    assert ask("POST", "/key?c=k", "secret").status == 400 and ask("POST", "/key?c=xx", "secret").status == 400
    assert ask("GET", "/../scripts/app_screen.py", "secret").status == 404
    p1, p2 = row(1, 1, b"\1\1"), row(2, 1, b"\2\2")
    pic.add([p1])
    one, two = ask("GET", "/stream", "secret"), ask("GET", "/stream", "secret")
    assert one.read(len(p1)) == p1 and two.read(len(p1)) == p1, "both viewers get the picture so far"
    pic.add([p2])
    assert one.read(len(p2)) == p2 and two.read(len(p2)) == p2
    srv.shutdown()


class FakeLink:
    """The serial side of monitor.c: answers only after a break, and falls silent without 'k'."""

    def __init__(self) -> None:
        self.on, self.t, self.down, self.log = False, 0.0, 0.0, b""
        self.in_waiting = 0

    @property
    def break_condition(self) -> bool:
        return self.down > 0

    @break_condition.setter
    def break_condition(self, on: bool) -> None:
        if not on and self.down and time.monotonic() - self.down >= 0.05:
            self.on, self.t = True, time.monotonic()
        self.down = time.monotonic() if on else 0.0

    def write(self, d: bytes) -> None:
        self.log += d
        self.t = time.monotonic()
        if b"x" in d:
            raise OSError("gone")

    def read(self, n: int) -> bytes:
        time.sleep(0.01)
        if b"x" in self.log:
            raise OSError("gone")
        return row(7, 1, b"\5\5") if self.on and time.monotonic() - self.t < 3 else b"log "


def test_board() -> None:
    pic = a.Picture()
    board, link = a.Board("none", pic), FakeLink()

    def run() -> None:
        try:
            board.watch(link)
        except OSError:
            pass

    t = threading.Thread(target=run, daemon=True)
    t.start()
    _, data = pic.since(0, 3)
    assert data == row(7, 1, b"\5\5")
    time.sleep(1.3)
    assert link.log.count(b"k") >= 2
    assert not board.send(b"x")
    t.join(2)
    assert not t.is_alive()


if __name__ == "__main__":
    for name, test in list(globals().items()):
        if name.startswith("test_"):
            test()
    print("ALL APP SCREEN TESTS PASSED!")
