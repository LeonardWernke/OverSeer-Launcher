#!/usr/bin/env python3
"""Move a board from an older flash layout to the OverSeer layout (one time, over USB).

Keeps NVS (settings, Wi-Fi, approved key state) and all files of the launcher's own file partition.
An app stays installed when its place does not change; otherwise run it again from the SD card.

    python scripts/migrate_layout.py --port COM3 --backup-dir <private folder>
    python scripts/migrate_layout.py --port COM3 --restore <backup.bin>

The backup is a copy of the whole flash. It can contain the Wi-Fi password: keep it private.
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import os
import pathlib
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = pathlib.Path(os.environ.get("OVERSEER_BUILD", ROOT / ".pio" / "build" / "cyd_2432s024r_phase1"))
FLASH_SIZE = 0x400000
PAGE, BLOCK, NAME_LEN, META_LEN = 256, 4096, 64, 4  # Must match sdkconfig (SPIFFS)
NVS = (0x9000, 0x4000)
OLD = [  # Equal slots, then the launcher home layout
    {"nvs": NVS, "ota_0": (0x10000, 0x1C0000), "ota_1": (0x1D0000, 0x1C0000), "storage": (0x390000, 0x60000)},
    {"nvs": NVS, "ota_0": (0x10000, 0x160000), "ota_1": (0x170000, 0x260000), "storage": (0x3D0000, 0x20000)},
]
NEW = {"nvs": NVS, "ota_0": (0x10000, 0x150000), "seerfs": (0x160000, 0x10000), "ota_1": (0x170000, 0x290000)}


def parse_table(raw: bytes) -> dict[str, tuple[int, int]]:
    out = {}
    for i in range(0, min(len(raw), 0xC00), 32):
        if raw[i:i + 2] != b"\xaa\x50":
            break
        off, size = struct.unpack_from("<II", raw, i + 4)
        out[raw[i + 12:i + 28].split(b"\0")[0].decode("ascii", "replace")] = (off, size)
    return out


def layout_matches(table: dict[str, tuple[int, int]], want: dict[str, tuple[int, int]]) -> bool:
    return all(table.get(k) == v for k, v in want.items())


def spiffs_read(img: bytes) -> dict[str, bytes]:
    """Return all live files. Raises ValueError when anything is inconsistent."""
    pages_per_block = BLOCK // PAGE
    lookup_pages = max(1, (pages_per_block * 2 + PAGE - 1) // PAGE)
    data_len = PAGE - 5
    heads: dict[int, tuple[int, str]] = {}
    data: dict[int, dict[int, bytes]] = {}
    for blk in range(len(img) // BLOCK):
        for pg in range(lookup_pages, pages_per_block):
            p = img[blk * BLOCK + pg * PAGE:blk * BLOCK + (pg + 1) * PAGE]
            lookup = struct.unpack_from("<H", img, blk * BLOCK + (pg - lookup_pages) * 2)[0]
            obj, span, flags = struct.unpack_from("<HHB", p)
            if lookup in (0x0000, 0xFFFF) or obj != lookup:
                continue  # Deleted or free
            # Flag bits are active low: 0 used, 1 final, 2 index, 6 index delete, 7 deleted
            if flags & 0x01 or flags & 0x02 or not flags & 0x80:
                continue
            if obj & 0x8000:
                if span == 0 and flags & 0x40:
                    size = struct.unpack_from("<I", p, 8)[0]
                    name = p[13:13 + NAME_LEN].split(b"\0")[0].decode("utf-8")
                    if obj & 0x7FFF in heads:
                        raise ValueError(f"Two headers for {name}")
                    heads[obj & 0x7FFF] = (size, name)
            else:
                if span in data.setdefault(obj, {}):
                    raise ValueError(f"Duplicate data page (object {obj}, page {span})")
                data[obj][span] = p[5:]
    files = {}
    for obj, (size, name) in heads.items():
        if size == 0xFFFFFFFF:
            size = 0
        count = (size + data_len - 1) // data_len
        parts = data.get(obj, {})
        if any(i not in parts for i in range(count)):
            raise ValueError(f"Missing data in {name}")
        if name in files:
            raise ValueError(f"Two files named {name}")
        files[name] = b"".join(parts[i] for i in range(count))[:size]
    return files


def spiffs_build(files: dict[str, bytes], size: int, spiffsgen: pathlib.Path) -> bytes:
    with tempfile.TemporaryDirectory() as td:
        src, out = pathlib.Path(td) / "src", pathlib.Path(td) / "out.bin"
        src.mkdir()
        for name, content in files.items():
            rel = name.lstrip("/")
            if not rel or any(c in rel for c in '/\\:') or rel in (".", ".."):
                raise ValueError(f"Unexpected file name {name!r}")
            (src / rel).write_bytes(content)
        subprocess.run([sys.executable, str(spiffsgen), str(size), str(src), str(out),
                        "--page-size", str(PAGE), "--block-size", str(BLOCK),
                        "--obj-name-len", str(NAME_LEN), "--meta-len", str(META_LEN),
                        "--use-magic", "--use-magic-len"], check=True, stdout=subprocess.DEVNULL)
        img = out.read_bytes()
    if len(img) != size or spiffs_read(img) != files:
        raise ValueError("New storage image does not contain the same files")
    return img


def self_test(spiffsgen: pathlib.Path) -> None:
    files = {"/a.txt": b"x" * 251, "/b.log": bytes(range(256)) * 40, "/c.pem": b"key", "/empty": b""}
    img = spiffs_build(files, NEW["seerfs"][1], spiffsgen)
    broken = bytearray(img)
    at = img.index(bytes(range(200)))
    broken[at - 5 - (at - 5) % PAGE + 4] &= 0x7F  # Mark one data page deleted
    try:
        spiffs_read(bytes(broken))
    except ValueError:
        print("Self-test passed")
        return
    raise SystemExit("Self-test FAILED: missing page not noticed")


def packages() -> pathlib.Path:
    return pathlib.Path(os.environ.get("PLATFORMIO_CORE_DIR", pathlib.Path.home() / ".platformio")) / "packages"


def esptool(args: argparse.Namespace, *cmd: str) -> None:
    tool = packages() / "tool-esptoolpy" / "esptool.py"
    run = [sys.executable, str(tool), "--chip", "esp32", "-p", args.port, "-b", str(args.baud), *cmd]
    if subprocess.run(run).returncode != 0:
        raise SystemExit(f"esptool failed: {cmd[0]}")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port")
    ap.add_argument("--baud", type=int, default=921600)
    ap.add_argument("--backup-dir", type=pathlib.Path)
    ap.add_argument("--restore", type=pathlib.Path)
    ap.add_argument("--self-test", action="store_true")
    ap.add_argument("--dry-run", action="store_true", help="Back up and check, but write nothing")
    args = ap.parse_args()
    spiffsgen = packages() / "framework-espidf" / "components" / "spiffs" / "spiffsgen.py"
    if args.self_test:
        return self_test(spiffsgen)
    if not args.port:
        ap.error("--port is required")
    if args.restore:
        if args.restore.stat().st_size != FLASH_SIZE:
            raise SystemExit("A backup must be exactly 4 MB")
        return esptool(args, "write_flash", "--flash_size", "keep", "0x0", str(args.restore))
    if not args.backup_dir:
        ap.error("--backup-dir is required")

    boot, table, app = (BUILD / n for n in ("bootloader.bin", "partitions.bin", "firmware.bin"))
    if not layout_matches(parse_table(table.read_bytes()), NEW):
        raise SystemExit("The build does not use the OverSeer layout. Build the project first.")
    if app.stat().st_size > NEW["ota_0"][1] or boot.stat().st_size > 0x7000:
        raise SystemExit("The build does not fit the OverSeer layout")

    args.backup_dir.mkdir(parents=True, exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    backup = args.backup_dir / f"flash-before-layout-{stamp}.bin"
    esptool(args, "read_flash", "0x0", hex(FLASH_SIZE), str(backup))
    flash = backup.read_bytes()
    if len(flash) != FLASH_SIZE:
        raise SystemExit("Backup is incomplete. Nothing was changed.")
    print(f"Backup: {backup}\nSHA-256: {hashlib.sha256(flash).hexdigest()}")

    current = parse_table(flash[0x8000:0x9000])
    if layout_matches(current, NEW):
        raise SystemExit("This board already uses the OverSeer layout. Nothing was changed.")
    old = next((o for o in OLD if layout_matches(current, o)), None)
    if old is None:
        raise SystemExit("Unknown flash layout. Nothing was changed.")
    keep_app = old["ota_1"][0] == NEW["ota_1"][0]
    off, size = old["storage"]
    files = spiffs_read(flash[off:off + size])
    for name, content in sorted(files.items()):
        print(f"  keep {name} ({len(content)} B)")
    image = spiffs_build(files, NEW["seerfs"][1], spiffsgen)
    if args.dry_run:
        print("Dry run: nothing was changed.")
        return

    with tempfile.TemporaryDirectory() as td:
        sto, blank2, blank1 = (pathlib.Path(td) / n for n in ("storage.bin", "otadata.bin", "app.bin"))
        sto.write_bytes(image)
        blank2.write_bytes(b"\xff" * 0x2000)  # Blank otadata starts ota_0
        blank1.write_bytes(b"\xff" * 0x1000)
        no_app = [] if keep_app else [hex(NEW["ota_1"][0]), str(blank1)]
        esptool(args, "write_flash", "0x1000", str(boot), "0x8000", str(table), "0xe000", str(blank2),
                "0x10000", str(app), *no_app, hex(NEW["seerfs"][0]), str(sto))
    print("Done. The board restarts with the OverSeer layout.")


if __name__ == "__main__":
    main()
