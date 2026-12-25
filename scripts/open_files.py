#!/usr/bin/env python3
"""Opens files that OverSeer has encrypted on the SD card (<name>.enc) on a PC.

Usage:
  python open_files.py photo.jpg.enc [more files]

It asks for the code of the key: Settings > Advanced > Secrets vault > Key for files. The code is not an
argument, because the shell would save it. The readable file is written next to the encrypted one. Nothing
is deleted, and an existing file is never replaced. Needs: pip install cryptography
"""

import argparse
import getpass
import hashlib
import hmac
import sys
from pathlib import Path

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

# The format is described in firmware/core/vault/card_file.h.
MAGIC = b"OSF1"
HEAD = 24
BLOCK = 4096
TAG = 16
SIGNS = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"


def mac(key: bytes, what: bytes) -> bytes:
    return hmac.new(key, what, hashlib.sha256).digest()


def read_code(text: str) -> bytes:
    """The key, or ValueError."""
    signs = text.upper().replace("O", "0").replace("I", "1").replace("L", "1")
    signs = "".join(c for c in signs if c not in " -")
    if len(signs) != 28 or any(c not in SIGNS for c in signs):
        raise ValueError("The code has 28 letters and digits")
    bits = 0
    for c in signs:
        bits = bits << 5 | SIGNS.index(c)
    key = (bits >> 12).to_bytes(16, "big")
    if int.from_bytes(mac(key, b"OverSeer card code")[:2], "big") >> 4 != bits & 0xFFF:
        raise ValueError("Wrong code: check each sign")
    return key


def nonce(block: int, last: bool) -> bytes:
    return bytes(7) + block.to_bytes(4, "big") + bytes([last])


def blocks(src, size: int, key: bytes):
    """The readable blocks of an open file. ValueError: not one of ours, another key, or damaged."""
    head = src.read(HEAD)
    if len(head) != HEAD or not head.startswith(MAGIC):
        raise ValueError("not a file from OverSeer")
    if head[4:8] != mac(key, b"OverSeer card key")[:4]:
        raise ValueError("encrypted with another key")
    gcm = AESGCM(mac(key, b"OverSeer card file" + head[8:]))
    left, n = size - HEAD, 0
    if left < TAG:
        raise ValueError("damaged: the end is missing")
    while left > 0:
        part = src.read(min(left, BLOCK + TAG))
        left -= len(part)
        try:
            yield gcm.decrypt(nonce(n, left == 0), part, head)
        except (InvalidTag, ValueError):
            raise ValueError("damaged or changed") from None
        n += 1


def open_file(path: Path, key: bytes) -> Path:
    if path.suffix.lower() != ".enc":
        raise ValueError("the name does not end with .enc")
    out = path.with_suffix("")
    if out.exists():
        raise ValueError(f"{out.name} exists already")
    part = path.with_name(out.name + ".part")
    with path.open("rb") as src, part.open("xb") as dst:
        try:
            for data in blocks(src, path.stat().st_size, key):
                dst.write(data)
        except BaseException:
            dst.close()
            part.unlink()
            raise
    part.rename(out)
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description="Opens .enc files from the SD card of OverSeer.")
    ap.add_argument("files", nargs="+", type=Path)
    args = ap.parse_args()
    try:
        key = read_code(getpass.getpass("Code of the key (not shown): "))
    except ValueError as e:
        print(e)
        return 1
    bad = 0
    for path in args.files:
        try:
            print(f"{path.name}: opened as {open_file(path, key).name}")
        except (ValueError, OSError) as e:
            print(f"{path.name}: {e}")
            bad += 1
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
