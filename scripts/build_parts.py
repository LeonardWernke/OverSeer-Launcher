#!/usr/bin/env python3
"""Puts the programs that OverSeer adds to apps into one file for the SD card.

    python scripts/build_parts.py              writes firmware/core/app_manager/parts_table.h
    python scripts/build_parts.py FILE         also writes the file for the card

Run it after build_loader.py, build_monitor.py or build_app_net.py. The firmware does not contain these
programs, only their SHA-256: a file with other content is not used (firmware/core/app_manager/parts.c).
"""

import hashlib
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DIR = ROOT / "firmware" / "core" / "app_manager"
TABLE = DIR / "parts_table.h"
# Header, size of one number in it. The order is that of rlp_part_t in parts.h.
PARTS = [("loader_image.h", 1), ("monitor_image.h", 1), ("net_image.h", 4)]


def content(name: str, width: int) -> bytes:
    text = (DIR / name).read_text(encoding="ascii")
    body = re.search(r"_image\[(\d+)\] = \{(.*?)\};", text, re.S)
    out = b"".join(int(v, 16).to_bytes(width, "little") for v in re.findall(r"0x[0-9a-f]+", body[2]))
    if len(out) != int(body[1]) * width:
        raise SystemExit(f"{name}: wrong size")
    return out


def build() -> tuple[bytes, str]:
    parts = [content(*p) for p in PARTS]
    whole = b"".join(parts)
    rows = ""
    at = 0
    for (name, _), p in zip(PARTS, parts):
        sha = ",".join(f"0x{b:02x}" for b in hashlib.sha256(p).digest())
        rows += f"    {{ {at}U, {len(p)}U, {{ {sha} }} }}, /* {name} */\n"
        at += len(p)
    table = (
        "#pragma once\n/* Made by scripts/build_parts.py. Do not edit. */\n#include <stdint.h>\n\n"
        f'#define PARTS_ID    "{hashlib.sha256(whole).hexdigest()[:8]}"\n'
        f"#define PARTS_BYTES {len(whole)}U\n\n"
        "static const struct { uint32_t at, len; uint8_t sha[32]; } k_parts[] = {\n" + rows + "};\n"
    )
    return whole, table


def file_name(table: str) -> str:
    return "parts-" + re.search(r'PARTS_ID +"(\w+)"', table)[1] + ".bin"


def main() -> None:
    whole, table = build()
    TABLE.write_text(table, encoding="ascii", newline="\n")
    print(f"{TABLE.name}: {len(whole)} bytes, {file_name(table)}")
    if len(sys.argv) > 1:
        Path(sys.argv[1]).write_bytes(whole)


if __name__ == "__main__":
    main()
