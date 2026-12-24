#!/usr/bin/env python3
"""Builds app_net/ into firmware/core/app_manager/net_image.h.

Run this after every change in app_net/ or in tools/app_screen.html. It needs the compiler that PlatformIO
has installed for the firmware. The header also holds a hash of the sources, and scripts/host_tests.py
fails when the two do not match.
"""

import gzip
import hashlib
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from build_monitor import tools

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "app_net" / "module.c"
CRYPT = ROOT / "app_net" / "crypt.h"
PAGE = ROOT / "tools" / "app_screen.html"
HEADER = ROOT / "firmware" / "core" / "app_manager" / "net_image.h"
BASE, OTHER = 0x400D0000, 0x40210000
FUNCTIONS = 11
AT_ENTRY, AT_FN = 2, 3
AT_BOX = AT_FN + FUNCTIONS
AT_KEY = AT_BOX + 1


def source_hash() -> str:
    h = hashlib.sha256()
    for f in (SRC, CRYPT, PAGE):
        h.update(f.name.encode() + b"\0" + f.read_bytes().replace(b"\r\n", b"\n") + b"\0")
    return h.hexdigest()


def words(b: bytes) -> list[int]:
    return list(struct.unpack(f"<{(len(b) + 3) // 4}I", b + bytes(-len(b) % 4)))


def build(base: int) -> list[int]:
    gcc, _ = tools()
    page = gzip.compress(PAGE.read_bytes().replace(b"\r\n", b"\n"), 9, mtime=0)
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        (t / "table.S").write_text(
            '.section .table, "a"\n.global mod_table\n.align 4\nmod_table: .ascii "SEERNET1"\n.word mod_start\n'
            f".space {4 * (FUNCTIONS + 1 + 6)}\n.word page, {len(page)}\n"
            "page: .word " + ", ".join(hex(w) for w in words(page)) + "\n")
        (t / "module.ld").write_text(
            f"ENTRY(mod_start)\nSECTIONS {{ . = {base:#x};\n"
            ".text : { KEEP(*(.table)) *(.rodata.text) . = ALIGN(4); *(.literal .literal.* .text .text.*) . = ALIGN(16); }\n"
            ".bad : { *(.rodata .rodata.* .data .data.* .bss .bss.* COMMON) }\n"
            'ASSERT(SIZEOF(.bad) == 0, "The module must not have variables or other constants")\n'
            "/DISCARD/ : { *(.comment) *(.xtensa.info) *(.xt.*) *(.eh_frame*) } }\n")
        subprocess.run([str(gcc), "-Os", "-std=gnu17", "-Wall", "-Wextra", "-Werror", "-ffreestanding", "-mtext-section-literals",
                        "-fno-jump-tables", "-fno-tree-switch-conversion", "-fno-tree-loop-distribute-patterns", "-g0",
                        "-nostdlib", "-Wl,--build-id=none", "-T", str(t / "module.ld"), str(t / "table.S"), str(SRC),
                        "-o", str(t / "module.elf")], check=True, cwd=t)
        d = (t / "module.elf").read_bytes()
    phoff = struct.unpack_from("<I", d, 28)[0]
    for i in range(struct.unpack_from("<H", d, 44)[0]):
        kind, off, vaddr, _, size = struct.unpack_from("<IIIII", d, phoff + 32 * i)
        if kind == 1 and vaddr <= base < vaddr + size:
            return words(d[off + base - vaddr:off + size])
    raise SystemExit("No code in the module")


def main() -> None:
    a, b = build(BASE), build(OTHER)
    # Words that hold an address move with the module, everything else must be the same
    moves = [i for i, (x, y) in enumerate(zip(a, b)) if x != y]
    if len(a) != len(b) or any((b[i] - a[i]) & 0xFFFFFFFF != OTHER - BASE for i in moves):
        raise SystemExit("The module cannot be moved")
    if len(a) % 4 or a[AT_ENTRY] == 0 or any(a[AT_FN:AT_KEY + 6]):
        raise SystemExit("Unexpected module")
    rows = "".join("    " + " ".join(f"0x{w:08x}," for w in a[i:i + 8]) + "\n" for i in range(0, len(a), 8))
    HEADER.write_text(
        "#pragma once\n/* Made by scripts/build_app_net.py from app_net/ and tools/app_screen.html. Do not edit.\n"
        f" * Sources: {source_hash()} */\n#include <stdint.h>\n\n"
        f"#define NET_BASE     0x{BASE:08X}U /* The addresses in it count from here */\n"
        f"#define NET_AT_ENTRY {AT_ENTRY}U\n#define NET_AT_FN    {AT_FN}U\n#define NET_AT_BOX   {AT_BOX}U\n#define NET_AT_KEY   {AT_KEY}U\n\n"
        f"static const uint16_t k_net_moves[{len(moves)}] = {{ {', '.join(map(str, moves))} }};\n"
        f"static const uint32_t k_net_image[{len(a)}] = {{\n{rows}}};\n", encoding="ascii", newline="\n")
    print(f"module: {4 * len(a)} B, {len(moves)} addresses")


if __name__ == "__main__":
    main()
