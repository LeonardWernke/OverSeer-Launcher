#!/usr/bin/env python3
"""Builds loader/ into firmware/core/app_manager/loader_image.h.

Run this after every change in loader/. It needs the compiler and ESP-IDF that PlatformIO has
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
SRC = ROOT / "loader"
BOARD = ROOT / "hardware" / "board_cyd_2432s024r.h"
HEADER = ROOT / "firmware" / "core" / "app_manager" / "loader_image.h"
MAX_SIZE = 0xE000  # The descriptor follows in the partition
MAPPED = (0x3F400000, 0x400D0000)


def source_hash() -> str:
    h = hashlib.sha256()
    for f in sorted([*SRC.iterdir(), BOARD], key=lambda p: p.name):
        h.update(f.name.encode() + b"\0" + f.read_bytes().replace(b"\r\n", b"\n") + b"\0")
    return h.hexdigest()


def compile_elf(out: Path) -> None:
    pio = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio")) / "packages"
    idf = pio / "framework-espidf" / "components"
    gcc = next(iter(sorted((pio / "toolchain-xtensa-esp-elf" / "bin").glob("xtensa-esp32-elf-gcc*"))), None)
    if gcc is None or not idf.is_dir():
        raise SystemExit("Build the firmware with PlatformIO once: compiler or ESP-IDF not found")
    gcc = gcc.with_name("xtensa-esp32-elf-gcc" + gcc.suffix.replace(".0", ""))
    inc = ["esp_rom/include", "esp_rom/esp32/include", "esp_rom/esp32/include/esp32", "esp_rom/esp32",
           "soc/include", "soc/esp32/include", "soc/esp32/register", "esp_common/include",
           "esp_app_format/include", "esp_hw_support/include", "hal/include", "hal/esp32/include",
           "xtensa/include", "xtensa/esp32/include", "bootloader_support/include"]
    ld = idf / "esp_rom" / "esp32" / "ld"
    with tempfile.TemporaryDirectory() as tmp:
        # The ESP-IDF headers want a configuration. The loader needs nothing from it.
        Path(tmp, "sdkconfig.h").write_text("#define CONFIG_IDF_TARGET_ESP32 1\n#define CONFIG_IDF_TARGET \"esp32\"\n"
                                            "#define CONFIG_IDF_TARGET_ARCH_XTENSA 1\n"
                                            "#define CONFIG_IDF_FIRMWARE_CHIP_ID 0\n"
                                            "#define CONFIG_SPI_FLASH_ROM_DRIVER_PATCH 1\n")
        subprocess.run(
            [str(gcc), "-O2", "-std=gnu17", "-Wall", "-Wextra", "-Werror", "-mlongcalls", "-ffreestanding",
             "-fno-jump-tables", "-fno-tree-switch-conversion", "-ffunction-sections", "-fdata-sections",
             "-ffile-prefix-map=" + str(ROOT) + "=.", "-g0", "-I", tmp, "-I", str(SRC), "-I", str(BOARD.parent)]
            + [x for i in inc for x in ("-isystem", str(idf / i))]
            + [str(SRC / f) for f in ("main.c", "fat_read.c", "sha256.c", "flash_rom.c")]
            + ["-isystem", str(idf / "esp_rom")]
            + ["-nostdlib", "-Wl,--gc-sections", "-Wl,--build-id=none", "-T", str(SRC / "loader.ld"),
               "-T", str(ld / "esp32.rom.ld"), "-T", str(ld / "esp32.rom.api.ld"),
               "-T", str(ld / "esp32.rom.libc-funcs.ld"), "-T", str(ld / "esp32.rom.spiflash_legacy.ld"),
               "-lgcc", "-o", str(out)], check=True)


def pack(elf: bytes) -> bytes:
    """An app image as the bootloader wants it, with checksum and SHA-256."""
    entry, phoff = struct.unpack_from("<II", elf, 24)
    phnum = struct.unpack_from("<H", elf, 44)[0]
    segs = []
    for i in range(phnum):
        kind, off, vaddr, _, size = struct.unpack_from("<IIIII", elf, phoff + 32 * i)
        if kind == 1 and size:
            segs.append((vaddr, elf[off:off + size] + bytes(-size % 4)))
    segs.sort(key=lambda s: (MAPPED.index(s[0] & 0xFFFF0000) if s[0] & 0xFFFF0000 in MAPPED else 9, s[0]))
    img = struct.pack("<BBBBIBBBBHBHH4sB", 0xE9, len(segs), 2, 0x20, entry, 0xEE, 0, 0, 0, 0, 0, 0, 0xFFFF,
                      bytes(4), 1)
    check = 0xEF
    for vaddr, data in segs:
        if vaddr & 0xFFFF0000 in MAPPED and (len(img) + 8) & 0xFFFF != vaddr & 0xFFFF:
            raise SystemExit(f"loader.ld: 0x{vaddr:08x} must end in {len(img) + 8:04x}")
        img += struct.pack("<II", vaddr, len(data)) + data
        for b in data:
            check ^= b
    img += bytes(15 - len(img) % 16) + bytes([check])
    return img + hashlib.sha256(img).digest()


def main() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        elf = Path(tmp) / "loader.elf"
        compile_elf(elf)
        img = pack(elf.read_bytes())
    if len(img) > MAX_SIZE:
        raise SystemExit("The loader is too big")
    rows = "".join("    " + "".join(f"0x{b:02x}," for b in img[i:i + 24]) + "\n" for i in range(0, len(img), 24))
    HEADER.write_text("#pragma once\n/* Made by scripts/build_loader.py from loader/. Do not edit.\n"
                      f" * Sources: {source_hash()} */\n#include <stdint.h>\n\n"
                      f"static const uint8_t k_loader_image[{len(img)}] = {{\n{rows}}};\n", encoding="ascii", newline="\n")
    print(f"loader image: {len(img)} B")


if __name__ == "__main__":
    sys.exit(main())
