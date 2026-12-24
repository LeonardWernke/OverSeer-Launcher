#!/usr/bin/env python3
"""Check a board over USB: is its launcher genuine, and are secrets readable in its flash?

    python scripts/check_board.py --port COM3                 compare with the newest release
    python scripts/check_board.py --port COM3 --release v2.4.0
    python scripts/check_board.py --port COM3 --firmware firmware.bin --bootloader bootloader.bin
    python scripts/check_board.py --port COM3 --find          also search the whole flash for texts

Use it before you enter the passphrase of the secrets vault when somebody else had the board. It reads
the flash through the chip's own USB loader, so software on the board cannot hide anything. It changes
nothing, but the board restarts. It does not check apps. Flashing OverSeer again is just as safe.

--find asks for the texts without showing them. The copy of the flash is deleted afterwards.
Exit code: 0 all good, 1 something is wrong, 2 not everything could be checked.
"""
from __future__ import annotations

import argparse
import getpass
import json
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import urllib.request
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
REPO = "LeonardWernke/OverSeer-Launcher"
FLASH_SIZE = 0x400000
BOOT, TABLE, OTADATA, SLOT = 0x1000, 0x8000, 0xE000, 0x10000
HEAD_END = 0x160000  # Everything up to the end of the launcher slot
OK, BAD, UNKNOWN = "OK", "WRONG", "NOT CHECKED"


def parse_table(raw: bytes) -> list[tuple[str, int, int, int, int]]:
    """Name, type, subtype, offset and size of each partition."""
    out = []
    for i in range(0, min(len(raw), 0xC00), 32):
        if raw[i:i + 2] != b"\xaa\x50":
            break
        kind, sub, off, size = struct.unpack_from("<BBII", raw, i + 2)
        out.append((raw[i + 12:i + 28].split(b"\0")[0].decode("ascii", "replace"), kind, sub, off, size))
    return out


def next_slot(otadata: bytes) -> int:
    """The slot that the bootloader is told to start: 0 launcher, 1 app."""
    best = 0
    for at in (0, 0x1000):
        seq = otadata[at:at + 4]
        crc = struct.unpack_from("<I", otadata, at + 28)[0]
        if seq != b"\xff" * 4 and zlib.crc32(seq, 0xFFFFFFFF) == crc:
            best = max(best, struct.unpack("<I", seq)[0])
    return (best - 1) % 2 if best else 0


def image_version(img: bytes) -> str:
    if img[:1] != b"\xe9" or img[32:36] != struct.pack("<I", 0xABCD5432):
        return "no program"
    return img[48:80].split(b"\0")[0].decode("ascii", "replace") or "?"


def check_launcher(flash: bytes, want: bytes) -> tuple[str, str]:
    have = flash[SLOT:SLOT + len(want)]
    if have == want:
        return OK, f"launcher {image_version(want)} is byte for byte the official one"
    a, b = image_version(have), image_version(want)
    if a != b:
        return BAD, f"the board has {a}, compared with {b}. Compare with the version of the board (--release)"
    return BAD, f"launcher says {a}, but {sum(x != y for x, y in zip(have, want))} bytes differ"


def check_bootloader(flash: bytes, want: bytes | None, exact: bool = False) -> tuple[str, str]:
    """exact: the file is known to be the one that was flashed. An update of the launcher keeps the old
    bootloader, and each build of it is a little different, so otherwise a difference proves nothing."""
    if want is None:
        return UNKNOWN, "bootloader: nothing to compare it with. Give the file that you flashed with --bootloader"
    have = flash[BOOT:BOOT + len(want)]
    # The flash tool may set mode and size in the header, and then the checksum at the end.
    same = have == want or (have[:2] == want[:2] and have[4:-32] == want[4:-32])
    if same:
        return OK, "bootloader is the same as in the file"
    if exact:
        return BAD, "bootloader is different from the file"
    return UNKNOWN, "bootloader is different: from another build, or changed by somebody. This cannot tell which"


def check_start(flash: bytes) -> tuple[str, str]:
    apps = [(n, s, o) for n, t, s, o, _ in parse_table(flash[TABLE:TABLE + 0xC00]) if t == 0]
    if (0x10, SLOT) not in [(s, o) for _, s, o in apps]:
        return BAD, "partition table: the launcher slot is not at its place"
    if any(s not in (0x10, 0x11) for _, s, _ in apps):
        return BAD, "partition table: there is another program that could start first"
    if next_slot(flash[OTADATA:OTADATA + 0x2000]) != 0:
        return BAD, "the installed app starts next, not the launcher. Press RESET at the board, then check again"
    return OK, "the launcher starts first"


def find_texts(flash: bytes, texts: list[bytes]) -> list[dict[str, int]]:
    """For each text: how often it stands in which part of the flash."""
    parts = parse_table(flash[TABLE:TABLE + 0xC00])
    out = []
    for text in texts:
        hits: dict[str, int] = {}
        at = flash.find(text)
        while at >= 0:
            name = next((n for n, _, _, o, s in parts if o <= at < o + s), "outside")
            hits[name] = hits.get(name, 0) + 1
            at = flash.find(text, at + 1)
        out.append(hits)
    return out


def ask_texts() -> list[bytes]:
    print("Texts to search for, such as a test Wi-Fi password. They are not shown. Empty line: done.")
    texts: list[bytes] = []
    while True:
        t = getpass.getpass(f"Text {len(texts) + 1}: ").encode("utf-8")
        if not t:
            return texts
        if len(t) < 6:
            print("  Too short: it would be found by chance")
            continue
        texts.append(t)


def download(tag: str) -> tuple[bytes, bytes | None, str]:
    base = f"https://api.github.com/repos/{REPO}/releases/"
    head = {"User-Agent": "overseer-check"}
    with urllib.request.urlopen(urllib.request.Request(base + (f"tags/{tag}" if tag else "latest"), headers=head)) as r:
        rel = json.load(r)

    def asset(name: str) -> bytes | None:
        url = next((a["browser_download_url"] for a in rel["assets"] if a["name"] == name), None)
        if not url:
            return None
        with urllib.request.urlopen(urllib.request.Request(url, headers=head)) as r:
            return r.read()

    fw = asset("firmware.bin")
    if not fw:
        raise SystemExit("This release has no firmware.bin")
    return fw, asset("bootloader.bin"), rel["tag_name"]  # Up to 2.4.0 without a bootloader


def read_flash(port: str, baud: int, size: int) -> bytes:
    core = pathlib.Path(os.environ.get("PLATFORMIO_CORE_DIR", pathlib.Path.home() / ".platformio"))
    tool = core / "packages" / "tool-esptoolpy" / "esptool.py"
    with tempfile.TemporaryDirectory() as td:
        out = pathlib.Path(td) / "flash.bin"
        run = [sys.executable, str(tool), "--chip", "esp32", "-p", port, "-b", str(baud), "read_flash", "0x0", hex(size), str(out)]
        if subprocess.run(run).returncode != 0:
            raise SystemExit("Reading the flash failed")
        return out.read_bytes()


def self_test() -> None:
    def entry(name: str, kind: int, sub: int, off: int, size: int) -> bytes:
        return b"\xaa\x50" + struct.pack("<BBII", kind, sub, off, size) + name.encode().ljust(16, b"\0") + b"\0" * 4

    def otadata(seq: int) -> bytes:
        raw = struct.pack("<I", seq)
        return (raw + b"\xff" * 24 + struct.pack("<I", zlib.crc32(raw, 0xFFFFFFFF))).ljust(0x1000, b"\xff")

    fw = (b"\xe9".ljust(32, b"\1") + struct.pack("<I", 0xABCD5432) + b"\0" * 12 + b"9.8.7".ljust(32, b"\0")).ljust(5000, b"\7")
    boot = b"\xe9\x03\x02\x20" + b"\5" * 996
    flash = bytearray(b"\xff" * FLASH_SIZE)
    flash[BOOT:BOOT + len(boot)] = boot
    table = entry("nvs", 1, 2, 0x9000, 0x4000) + entry("ota_0", 0, 0x10, SLOT, 0x150000) + entry("ota_1", 0, 0x11, 0x170000, 0x290000)
    flash[TABLE:TABLE + len(table)] = table
    flash[SLOT:SLOT + len(fw)] = fw

    def changed(at: int, data: bytes) -> bytes:
        f = bytearray(flash)
        f[at:at + len(data)] = data
        return bytes(f)

    good = bytes(flash)
    assert check_launcher(good, fw)[0] == check_bootloader(good, boot)[0] == check_start(good)[0] == OK
    assert check_launcher(changed(SLOT + 4000, b"x"), fw)[0] == BAD
    assert check_launcher(good, fw.replace(b"9.8.7", b"9.8.6"))[0] == BAD
    assert check_bootloader(good, None)[0] == UNKNOWN
    assert check_bootloader(changed(BOOT + 500, b"x"), boot)[0] == UNKNOWN
    assert check_bootloader(changed(BOOT + 500, b"x"), boot, True)[0] == BAD
    assert check_bootloader(good, boot, True)[0] == OK
    assert check_bootloader(changed(BOOT + 2, b"\0\0"), boot)[0] == OK
    assert check_start(changed(TABLE + len(table), entry("factory", 0, 0, 0x300000, 0x10000)))[0] == BAD
    assert check_start(changed(TABLE + 32, entry("ota_0", 0, 0x10, 0x200000, 0x10000)))[0] == BAD
    assert check_start(changed(OTADATA, otadata(1) + otadata(2)))[0] == BAD
    assert check_start(changed(OTADATA, otadata(3) + otadata(2)))[0] == OK
    f = changed(0x9100, b"secret-text")
    f = f[:0x200000] + b"secret-text" * 2 + f[0x200000 + 22:]
    assert find_texts(f, [b"secret-text", b"not there"]) == [{"nvs": 1, "ota_1": 2}, {}]
    print("PASS check_board self-test")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port")
    ap.add_argument("--baud", type=int, default=460800)
    ap.add_argument("--dump", type=pathlib.Path, help="Use a copy of the whole flash instead of a board")
    ap.add_argument("--release", default="", help="Release to compare with, such as v2.4.0 (default: the newest)")
    ap.add_argument("--firmware", type=pathlib.Path, help="Compare with this file instead of a release")
    ap.add_argument("--bootloader", type=pathlib.Path, help="The one that was flashed. Default: that of the release")
    ap.add_argument("--find", action="store_true", help="Search the whole flash for texts")
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args()
    if args.self_test:
        self_test()
        return 0
    if not args.port and not args.dump:
        ap.error("--port or --dump is required")

    texts = ask_texts() if args.find else []
    if args.firmware:
        want, boot, name = args.firmware.read_bytes(), None, str(args.firmware)
    else:
        want, boot, name = download(args.release)
    if args.bootloader:
        boot = args.bootloader.read_bytes()
    flash = args.dump.read_bytes() if args.dump else read_flash(args.port, args.baud, FLASH_SIZE if texts else HEAD_END)
    if len(flash) < HEAD_END or (texts and len(flash) != FLASH_SIZE):
        raise SystemExit("The copy of the flash is incomplete")

    print(f"\nCompared with {name}" + (f" and {args.bootloader}" if args.bootloader else ""))
    results = [check_start(flash), check_launcher(flash, want), check_bootloader(flash, boot, bool(args.bootloader))]
    for state, text in results:
        print(f"  {state:11s} {text}")
    found = False
    for i, hits in enumerate(find_texts(flash, texts), 1):
        found |= bool(hits)
        print(f"  Text {i}: " + (", ".join(f"{n} times in {p}" for p, n in hits.items()) if hits else "not found"))
    states = [s for s, _ in results]
    if BAD in states:
        print("Do NOT enter your passphrase. Flash OverSeer again first.")
    elif UNKNOWN in states:
        print("The bootloader starts first and could change what runs after it. If somebody else had the board, flash\n"
              "OverSeer again with its bootloader before you enter your passphrase.")
    return 1 if BAD in states or found else 2 if UNKNOWN in states else 0


if __name__ == "__main__":
    sys.exit(main())
