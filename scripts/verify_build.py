#!/usr/bin/env python3
"""Verify partition table math, binary fit, ESP32 image magic, and app descriptor."""

import hashlib
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PART = ROOT / "partitions" / "partitions_dual_ota_4mb.csv"
BIN  = ROOT / ".pio" / "build" / "cyd_2432s024r_phase1" / "firmware.bin"
BL   = ROOT / ".pio" / "build" / "cyd_2432s024r_phase1" / "bootloader.bin"


def verify_partitions() -> dict[str, int]:
    prev_end = 0x9000
    sizes: dict[str, int] = {}
    print("=== Partition Table Check ===")
    for raw in PART.read_text().splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        name, ptype, subtype, off_s, size_s = [c.strip() for c in line.split(",")[:5]]
        off, size = int(off_s, 16), int(size_s, 16)
        assert off >= prev_end, f"Overlap at {name}"
        assert off + size <= 0x400000, f"{name} exceeds 4 MB"
        if ptype == "app":
            assert off % 0x10000 == 0 and size % 0x10000 == 0, f"{name} not 64 KB aligned"
        print(f"  OK {name:9s} {ptype:4s}/{subtype:8s} {hex(off):>8s} + {hex(size):>8s} = {hex(off+size):>8s}")
        prev_end = off + size
        sizes[name] = size
    return sizes


def verify_binary(sizes: dict[str, int]) -> None:
    print("\n=== Firmware Binary Check ===")
    assert BIN.is_file(), f"Missing {BIN}"
    data = BIN.read_bytes()
    assert data[0] == 0xE9, f"Bad ESP32 image magic: {hex(data[0])}"
    assert len(data) <= sizes["ota_0"], f"Binary exceeds ota_0 ({len(data)} > {sizes['ota_0']})"
    # esp_app_desc_t magic sits at offset 0x20 inside ESP32 image segment 0
    desc_off = 0x20
    desc_magic = struct.unpack_from("<I", data, desc_off)[0]
    assert desc_magic == 0xABCD5432, f"Bad esp_app_desc_t magic at 0x20: {hex(desc_magic)}"
    ver = data[desc_off + 16 : desc_off + 48].split(b"\x00", 1)[0].decode("ascii", "replace")
    proj = data[desc_off + 48 : desc_off + 80].split(b"\x00", 1)[0].decode("ascii", "replace")
    sha = hashlib.sha256(data).hexdigest()
    pct = 100.0 * len(data) / sizes["ota_0"]
    print(f"  OK {BIN.name}: {len(data)} B ({pct:.1f}% of ota_0)")
    print(f"  OK project={proj} version={ver} magic=0xE9 desc=0xABCD5432")
    print(f"  OK sha256={sha}")
    if BL.is_file():
        bld = BL.read_bytes()
        assert bld[0] == 0xE9 and len(bld) <= 0x7000, f"Bootloader unexpected size {len(bld)}"
        print(f"  OK bootloader.bin: {len(bld)} B (fits 0x1000..0x8000)")


def main() -> None:
    sizes = verify_partitions()
    if BIN.is_file():
        verify_binary(sizes)
    else:
        print("  SKIP binary check (not compiled yet)")
    print("\nALL VERIFICATIONS PASSED!")


if __name__ == "__main__":
    main()
