#!/usr/bin/env python3
"""Tests for scripts/open_files.py. tests/test_card_file.c makes the same example with the code of the board."""
import hashlib
import sys
import tempfile
from pathlib import Path

from cryptography.hazmat.primitives.ciphers.aead import AESGCM

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import open_files as of

KEY = bytes(range(16))
CODE = "000G-40R4-0M30-E209-185G-R38E-1Z10"
SHA = "fb9fdd332c67abf116abdad0e78e0dd4e61e0933d6843754211ad1472d3e3618"


def seal(plain: bytes, key: bytes, salt: bytes) -> bytes:
    head = of.MAGIC + of.mac(key, b"OverSeer card key")[:4] + salt
    gcm = AESGCM(of.mac(key, b"OverSeer card file" + salt))
    parts = [plain[i:i + of.BLOCK] for i in range(0, len(plain), of.BLOCK)] or [b""]
    return head + b"".join(gcm.encrypt(of.nonce(n, n == len(parts) - 1), p, head) for n, p in enumerate(parts))


def fails(f, *a):
    try:
        f(*a)
    except ValueError:
        return True
    return False


def main():
    plain = bytes((i * 31 + i // 256) & 255 for i in range(5000))
    data = seal(plain, KEY, bytes(range(0xF0, 0x100)))
    assert hashlib.sha256(data).hexdigest() == SHA, hashlib.sha256(data).hexdigest()
    assert of.read_code(CODE) == KEY
    assert of.read_code(CODE.lower().replace("-", " ").replace("0", "o").replace("1", "i")) == KEY
    assert fails(of.read_code, CODE[:-1] + ("7" if CODE[-1] != "7" else "8")) and fails(of.read_code, "")

    with tempfile.TemporaryDirectory() as d:
        p = Path(d) / "a b.txt.enc"
        for size in (0, 1, 4096, 4097, 5000):
            p.write_bytes(seal(plain[:size], KEY, b"s" * 16))
            out = of.open_file(p, KEY)
            assert out.name == "a b.txt" and out.read_bytes() == plain[:size] and p.exists()
            assert fails(of.open_file, p, KEY), "must not replace a file"
            out.unlink()
        bad = [data[:-1], data[:24 + 4112], data[:20], data[:24], b"", data[:40] + bytes([data[40] ^ 1]) + data[41:], b"X" + data[1:]]
        for b in bad:
            p.write_bytes(b)
            assert fails(of.open_file, p, KEY) and [x.name for x in Path(d).iterdir()] == [p.name]
        p.write_bytes(data)
        assert fails(of.open_file, p, bytes(16))
        q = p.rename(Path(d) / "a.txt")
        assert fails(of.open_file, q, KEY)
    print("open_files tests ok")


if __name__ == "__main__":
    main()
