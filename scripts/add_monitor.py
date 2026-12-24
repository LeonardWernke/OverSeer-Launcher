#!/usr/bin/env python3
"""Adds the app monitor to a finished app file (.bin), as OverSeer does during an install.

    python scripts/add_monitor.py app.bin app-monitor.bin

For tests and for apps that you flash without OverSeer. The rules are the same as in
firmware/core/app_manager/app_fix_logic.c, and tests/test_monitor.c compares the two.
"""

import hashlib
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HEADER = ROOT / "firmware" / "core" / "app_manager" / "monitor_image.h"
VECTORS = 0x40080000
AT_NMI, AT_USER, AT_GAP = 0x2C0, 0x340, 0x380
MONITOR_AT = 0x400C0400


class NotPossible(Exception):
    pass


def monitor_image() -> bytes:
    return bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2}),", HEADER.read_text(encoding="ascii")))


def call0(at: int, to: int) -> bytes:
    n = (to - (at & ~3) - 4) >> 2
    return ((n & 0x3FFFF) << 6 | 0x05).to_bytes(3, "little")


def call0_target(at: int, b: bytes) -> int:
    n = int.from_bytes(b, "little") >> 6
    return (at & ~3) + 4 + ((n - 0x40000 if n & 0x20000 else n) << 2)


def is_call0(b: bytes) -> bool:
    return b[0] & 0x3F == 0x05


def patch_vectors(v: bytearray, monitor: bytes) -> int:
    """Changes the first 0x3C0 bytes of the vector segment. Returns the address of the app's handler."""
    level1, nmi = struct.unpack_from("<II", monitor, 8)
    if (v[AT_NMI:AT_NMI + 3] != b"\x00\xd7\x13" or not is_call0(v[AT_NMI + 3:AT_NMI + 6]) or
            v[AT_USER:AT_USER + 3] != b"\x00\xd1\x13" or not is_call0(v[AT_USER + 3:AT_USER + 6]) or
            any(v[AT_GAP:AT_GAP + 0x40])):
        raise NotPossible("the start of the program is built in another way")
    own = call0_target(VECTORS + AT_USER + 3, v[AT_USER + 3:AT_USER + 6])
    v[AT_NMI + 3:AT_NMI + 6] = call0(VECTORS + AT_NMI + 3, nmi)
    v[AT_USER + 3:AT_USER + 6] = ((AT_GAP - AT_USER - 7) << 6 | 0x06).to_bytes(3, "little")  # j gap
    gap = VECTORS + AT_GAP
    # rsr a0, PRID / bbsi a0, 1, +3 (core 1: its bit 1 is set) / call0 monitor / call0 own handler
    v[AT_GAP:AT_GAP + 12] = (bytes.fromhex("00eb03") + bytes.fromhex("17e002") + call0(gap + 6, level1) +
                             call0(gap + 9, own))
    return own


def add(app: bytes, monitor: bytes | None = None) -> bytes:
    monitor = monitor or monitor_image()
    if app[0] != 0xE9 or app[12:14] != b"\0\0" or app[1] >= 16:
        raise NotPossible("not an app for the ESP32")
    out, at, own = bytearray(app[:24]), 24, None
    out[1] += 1
    for _ in range(app[1]):
        addr, size = struct.unpack_from("<II", app, at)
        seg = bytearray(app[at + 8:at + 8 + size])
        if any(addr < base + 0x2000 and addr + size > base + 0x400 for base in (0x400C0000, 0x3FF80000)):
            raise NotPossible("the app uses the memory of the monitor itself")
        if addr == VECTORS and size >= AT_GAP + 0x40:
            own = patch_vectors(seg, monitor)
        out += app[at:at + 8] + seg
        at += 8 + size
    if own is None:
        raise NotPossible("no vector table found")
    out += struct.pack("<II", MONITOR_AT, len(monitor)) + monitor[:16] + struct.pack("<I", own) + monitor[20:]
    check, pos = 0xEF, 24
    for _ in range(out[1]):
        size = struct.unpack_from("<I", out, pos + 4)[0]
        for b in out[pos + 8:pos + 8 + size]:
            check ^= b
        pos += 8 + size
    out += bytes(15 - len(out) % 16) + bytes([check])
    return bytes(out) + (hashlib.sha256(out).digest() if app[23] == 1 else b"")


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    try:
        data = add(Path(sys.argv[1]).read_bytes())
    except NotPossible as e:
        raise SystemExit(f"Not possible: {e}") from None
    Path(sys.argv[2]).write_bytes(data)
    print(f"{sys.argv[2]}: {len(data)} B")


if __name__ == "__main__":
    main()
