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


def test_crypt() -> None:
    """RFC 8439, 2.8.2 has additional data, so this compares with values that OpenSSL made."""
    key, nonce = bytes(range(32)), bytes(range(12))
    want = ("89fa0a032d12a347bf8a35f89410006cd961a0f44561bbaefe8e35de69ddb823cca10ed0c23b97bf1f1b5cf349b9a10c4eb5"
            "9b47c91d8eac2a81e33cac72a0e93939fe8ea1516aae8c5f07f7543192be8a8f15613b3fa669560eaa5584205ce02dbf0e90"
            "ea8c31f2c549d9f8c26c82fd3d277e13")
    assert a.seal_slow(key, nonce, bytes(range(100))).hex() == want == a.seal(key, nonce, bytes(range(100))).hex()
    # The same values as in tests/test_app_net_module.c
    session = a.session_key("ABCDEFGHIJKLMNOPQRSTUV", bytes(range(16)))
    assert a.proof(session, 1, b"w") == "01000000c05f4e0a86a2665ab84107c98ad0e05e9b"
    assert a.open_proof(session, a.proof(session, 5, b"x")) == (5, b"x")
    down = a.proof(session, 2, bytes([116, 172, 162, 150]))
    assert down == "0200000095b8ef73f715dfcc739d6811ba2aa50c6c4fe1f1"
    assert a.open_proof(session, down) == (2, bytes([116, 172, 162, 150]))
    for text in ("zz", "", down[:-2], down + "00", down[:-1] + ("0" if down[-1] != "0" else "1"), a.proof(session, 5, b"xx")):
        assert a.open_proof(session, text) == (-1, b""), text
    assert all(a.allowed(k) for k in (b"a", b"x", b"t\x80\x80\x80"))
    assert not any(a.allowed(k) for k in (b"", b"s", b"t", b"k", b"tx\x80\x80", b"x\x80\x80\x80"))


def test_server() -> None:
    pic, board = a.Picture(), FakeBoard()
    srv = a.Server(("127.0.0.1", 0), board, pic, "secret")
    threading.Thread(target=srv.serve_forever, daemon=True).start()

    def ask(method: str, path: str, key: str = "") -> http.client.HTTPResponse:
        c = http.client.HTTPConnection("127.0.0.1", srv.server_port, timeout=5)
        c.request(method, path, headers={"X-Key": key} if key else {})
        return c.getresponse()

    def watch() -> tuple[bytes, http.client.HTTPResponse]:
        k = a.session_key("secret", ask("GET", "/hello").read())
        return k, ask("GET", "/stream", a.proof(k, 0, b"s"))

    def piece(k: bytes, r: http.client.HTTPResponse, number: int) -> bytes:
        n = int.from_bytes(r.read(2), "little")
        sealed = r.read(n + 16)
        nonce = a.struct.pack("<III", 2, number, 0)
        data = a.seal(k, nonce, sealed[:n])[:n]
        assert a.seal(k, nonce, data) == sealed
        return data

    assert b"<canvas" in ask("GET", "/").read()
    assert ask("GET", "/stream").status == 403 and ask("GET", "/stream", "secret").status == 403
    assert ask("POST", "/key").status == 403 and board.sent == b""
    assert ask("GET", "/../scripts/app_screen.py").status == 404 and ask("POST", "/other").status == 404
    p1, p2 = row(1, 1, b"\1\1"), row(2, 1, b"\2\2")
    pic.add([p1])
    k1, one = watch()
    k2, two = watch()
    assert k1 != k2
    assert piece(k1, one, 0) == p1 and piece(k2, two, 0) == p1, "both viewers get the picture so far"
    pic.add([p2])
    assert piece(k1, one, 1) == p2 and piece(k2, two, 1) == p2
    assert ask("GET", "/stream", a.proof(k1, 0, b"s")).status == 403, "a recorded request does nothing"
    assert ask("POST", "/key", a.proof(k2, 1, b"x")).status == 204 and board.sent == b"x"
    assert ask("POST", "/key", a.proof(k2, 1, b"x")).status == 403 and board.sent == b"x"
    assert ask("POST", "/key", a.proof(k1, 1, b"w")).status == 204 and board.sent == b"xw"
    assert ask("POST", "/key", a.proof(k1, 2, b"k")).status == 403 and board.sent == b"xw"
    assert ask("POST", "/key", a.proof(k1, 3, b"t\x81\x82\x90")).status == 204 and board.sent == b"xwt\x81\x82\x90"
    assert ask("POST", "/key", a.proof(k1, 3, b"t\x81\x82\x80")).status == 403 and board.sent == b"xwt\x81\x82\x90"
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
