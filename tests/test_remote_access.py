"""Test of scripts/remote_access.py against a small HTTPS server with a self-signed certificate."""
import datetime
import hashlib
import http.client
import http.server
import pathlib
import ssl
import sys
import tempfile
import threading

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "scripts"))
import remote_access as ra  # noqa: E402

seen = []


class Board(http.server.BaseHTTPRequestHandler):
    def _do(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        seen.append((self.command, self.path, dict(self.headers), body))
        out = b"x" * 50000 if self.path == "/big" else b"hello"
        self.send_response(429 if self.path == "/busy" else 200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Security-Policy", "default-src 'none'")
        self.send_header("X-Other", "1")
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)

    do_GET = do_POST = _do

    def log_message(self, *a):
        pass


def start(srv):
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv.server_address[1]


def ask(port, method, path, body=None, headers=None):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    c.request(method, path, body, headers or {})
    r = c.getresponse()
    data = r.read()
    c.close()
    return r, data


def main():
    key = ec.generate_private_key(ec.SECP256R1())
    name = x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, "OverSeer")])
    now = datetime.datetime(2026, 1, 1)
    cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
            .serial_number(1).not_valid_before(now).not_valid_after(now + datetime.timedelta(days=7000))
            .sign(key, hashes.SHA256()))
    with tempfile.TemporaryDirectory() as d:
        pem = pathlib.Path(d) / "c.pem"
        pem.write_bytes(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                          serialization.NoEncryption()) + cert.public_bytes(serialization.Encoding.PEM))
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(pem)
    board = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Board)
    board.socket = ctx.wrap_socket(board.socket, server_side=True)
    bport = start(board)

    sha = hashlib.sha256(cert.public_bytes(serialization.Encoding.DER)).hexdigest().upper()
    pin = ra.parse_cert(":".join(sha[i:i + 2] for i in range(0, 16, 2)))
    port = start(ra.Bridge(("127.0.0.1", 0), "127.0.0.1", bport, pin))

    r, data = ask(port, "GET", "/", headers={"Cookie": "a=b"})
    assert r.status == 200 and data == b"hello"
    assert r.getheader("Content-Security-Policy") and not r.getheader("X-Other")
    assert "Cookie" not in seen[-1][2]
    r, data = ask(port, "GET", "/big")
    assert len(data) == 50000
    up = bytes(range(256)) * 1000
    r, _ = ask(port, "POST", "/api/fs/put?path=%2Fa.bin", up, {"X-RLP-Token": "t", "X-RLP-CSRF": "c"})
    assert r.status == 200 and seen[-1][3] == up and seen[-1][1] == "/api/fs/put?path=%2Fa.bin"
    assert seen[-1][2]["x-rlp-token"] == "t" and seen[-1][2]["x-rlp-csrf"] == "c"
    assert ask(port, "GET", "/busy")[0].status == 429

    for host in ("localhost:8480", "home.tail1234.ts.net"):
        assert ask(port, "GET", "/", headers={"Host": host})[0].status == 200, host
    n = len(seen)
    for host in ("evil.example", "evil-ts.net", "ts.net.evil.example", "127.0.0.1.evil.example"):
        assert ask(port, "GET", "/", headers={"Host": host})[0].status == 403, host
    assert ra.host_ok("board.home:443", "board.home") and not ra.host_ok("", "")
    assert ask(port, "POST", "/x", b"1", {"Sec-Fetch-Site": "cross-site"})[0].status == 403
    assert ask(port, "POST", "/x", b"", {"Content-Length": "99999999"})[0].status == 413
    wrong = start(ra.Bridge(("127.0.0.1", 0), "127.0.0.1", bport, bytes(8)))
    r, data = ask(wrong, "POST", "/api/auth", b'{"pin":"123456"}')
    assert r.status == 502 and b"certificate" in data
    assert len(seen) == n, "Nothing may reach the board in these cases"
    dead = start(ra.Bridge(("127.0.0.1", 0), "127.0.0.1", 1, pin))
    assert ask(dead, "GET", "/")[0].status == 502
    for bad in ("", "AB:CD", "zz" * 8):
        try:
            ra.parse_cert(bad)
        except ValueError:
            continue
        raise AssertionError(bad)
    print("PASS remote access bridge")


if __name__ == "__main__":
    main()
