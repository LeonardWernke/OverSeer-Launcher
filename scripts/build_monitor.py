#!/usr/bin/env python3
"""Builds monitor/ into firmware/core/app_manager/monitor_image.h.

Run this after every change in monitor/. It needs the compiler and ESP-IDF that PlatformIO has
installed for the firmware. The header also holds a hash of the sources, and scripts/host_tests.py
fails when the two do not match.
"""

import hashlib
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "monitor"
BOARD = ROOT / "hardware" / "board_cyd_2432s024r.h"
HEADER = ROOT / "firmware" / "core" / "app_manager" / "monitor_image.h"
CODE_AT = 0x400C0400
MAX_SIZE = 0x17C0  # As in monitor.ld


def source_hash() -> str:
    h = hashlib.sha256()
    for f in sorted([*SRC.iterdir(), BOARD], key=lambda p: p.name):
        h.update(f.name.encode() + b"\0" + f.read_bytes().replace(b"\r\n", b"\n") + b"\0")
    return h.hexdigest()


def tools() -> tuple[Path, Path]:
    pio = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio")) / "packages"
    idf = pio / "framework-espidf" / "components"
    gcc = next(iter(sorted((pio / "toolchain-xtensa-esp-elf" / "bin").glob("xtensa-esp32-elf-gcc*"))), None)
    if gcc is None or not idf.is_dir():
        raise SystemExit("Build the firmware with PlatformIO once: compiler or ESP-IDF not found")
    return gcc.with_name("xtensa-esp32-elf-gcc" + gcc.suffix.replace(".0", "")), idf


def build(test: bool = False) -> bytes:
    gcc, idf = tools()
    inc = ["soc/include", "soc/esp32/include", "soc/esp32/register", "esp_common/include", "hal/include",
           "xtensa/include", "xtensa/esp32/include", "esp_rom/include"]
    with tempfile.TemporaryDirectory() as tmp:
        Path(tmp, "sdkconfig.h").write_text("#define CONFIG_IDF_TARGET_ESP32 1\n#define CONFIG_IDF_TARGET_ARCH_XTENSA 1\n")
        elf = Path(tmp) / "monitor.elf"
        # call0: the code must not depend on register windows, which belong to the app
        flags = ([str(gcc), "-Os", "-std=gnu17", "-Wall", "-Wextra", "-Werror", "-ffreestanding", "-mabi=call0",
                  "-mtext-section-literals", "-fno-jump-tables", "-fno-tree-switch-conversion",
                  "-fno-tree-loop-distribute-patterns", "-fno-branch-count-reg",
                  "-ffile-prefix-map=" + str(ROOT) + "=.", "-g0", "-I", tmp, "-I", str(BOARD.parent)]
                 + (["-DMON_TEST"] if test else [])
                 + [x for i in inc for x in ("-isystem", str(idf / i))])
        listing = subprocess.run([*flags, "-S", "-o", "-", str(SRC / "monitor.c")], check=True,
                                 capture_output=True, text=True).stdout
        subprocess.run([*flags, str(SRC / "vectors.S"), str(SRC / "monitor.c"), "-nostdlib", "-Wl,--build-id=none",
                        "-T", str(SRC / "monitor.ld"), "-o", str(elf)], check=True)
        data = elf.read_bytes()
    words = {line.split()[0] for line in listing.splitlines() if line.startswith("\t")}
    # Hardware loops would need their registers saved. Windowed calls would move the app's registers.
    bad = [w for w in words if w.startswith(("loop", "entry", "retw", "call4", "call8", "call12", "callx4", "callx8", "callx12"))]
    if bad:
        raise SystemExit(f"The monitor must not use: {', '.join(sorted(bad))}")
    phoff = struct.unpack_from("<I", data, 28)[0]
    for i in range(struct.unpack_from("<H", data, 44)[0]):
        kind, off, vaddr, _, size = struct.unpack_from("<IIIII", data, phoff + 32 * i)
        if kind == 1 and vaddr == CODE_AT and size:
            img = data[off:off + size] + bytes(-size % 4)
            if img[:8] != b"SEERMON1" or len(img) > MAX_SIZE:
                raise SystemExit("Unexpected monitor image")
            return img
    raise SystemExit("No code in the monitor")


def main() -> None:
    img = build()
    rows = "".join("    " + "".join(f"0x{b:02x}," for b in img[i:i + 24]) + "\n" for i in range(0, len(img), 24))
    HEADER.write_text("#pragma once\n/* Made by scripts/build_monitor.py from monitor/. Do not edit.\n"
                      f" * Sources: {source_hash()} */\n#include <stdint.h>\n\n"
                      f"#define MONITOR_NET_BOX 0x{struct.unpack_from('<I', img, 20)[0]:08x}U /* Address of mon_net (monitor/vectors.S) */\n\n"
                      f"static const uint8_t k_monitor_image[{len(img)}] = {{\n{rows}}};\n", encoding="ascii", newline="\n")
    print(f"monitor: {len(img)} B")


if __name__ == "__main__":
    sys.exit(main())
