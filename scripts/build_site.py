#!/usr/bin/env python3
"""Fill site/ (the web installer) with firmware and documents, and show it on this computer.

    python scripts/build_site.py                 copy what is built in .pio/build
    python scripts/build_site.py --require-all   fail if a build is missing (used by CI)
    python scripts/build_site.py --serve         also open http://localhost:8000

Build first, one after the other: pio run -e cyd_2432s024r_phase1, -e esp32s3, -e headless, -e headless_s3
Browsers allow Web Serial only on https:// and on localhost, so a double click on index.html is not enough.
"""
from __future__ import annotations

import argparse
import datetime
import functools
import hashlib
import http.server
import json
import pathlib
import re
import shutil
import struct
import subprocess
import sys

import build_parts

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / ".pio" / "build"
SITE = ROOT / "site"
OUT = SITE / "generated"  # Not in git

SLOT, SLOT_SIZE = 0x10000, 0x150000
CHIP_ID = {"ESP32": 0, "ESP32-S3": 9}
FLASH_CODE = {4: 2, 16: 4}  # Size in MB -> upper half of byte 3 of an image

# Build target, chip, flash size in MB. Each is for all boards with the chip.
BUILDS = [
    ("cyd_2432s024r_phase1", "ESP32", 4),
    ("esp32s3", "ESP32-S3", 16),
    ("headless", "ESP32", 4),
    ("headless_s3", "ESP32-S3", 16),
]

# File, title and group in the Read tab
DOCS = [
    ("docs/USER_MANUAL.md", "Manual", "Use it"),
    ("docs/FEATURES.md", "All features", "Use it"),
    ("docs/APPS_AND_SLOTS.md", "Apps and signing", "Use it"),
    ("docs/REMOTE_ACCESS.md", "Remote access", "Use it"),
    ("docs/HEADLESS.md", "Boards without a screen", "Use it"),
    ("docs/APP_LINK.md", "Live screen for apps", "Use it"),
    ("docs/PRIVACY.md", "Privacy", "Trust it"),
    ("docs/SECURITY_MODEL.md", "Security model", "Trust it"),
    ("docs/KEY_PROVISIONING.md", "Update key", "Trust it"),
    ("docs/KNOWN_ISSUES.md", "Known issues", "Trust it"),
    ("docs/HARDWARE_COMPATIBILITY.md", "Boards and pins", "Look inside"),
    ("docs/PARTITION_LAYOUT.md", "Flash layout", "Look inside"),
    ("docs/BOOT_ARCHITECTURE.md", "Boot", "Look inside"),
    ("docs/ARCHITECTURE.md", "Architecture", "Look inside"),
    ("docs/BUILD_INSTRUCTIONS.md", "Building", "Look inside"),
    ("docs/CHANGELOG.md", "Changes", "Look inside"),
    ("docs/ROADMAP.md", "Roadmap", "Look inside"),
]


def check_image(data: bytes, name: str, chip: str, flash_mb: int) -> None:
    """An image for another chip or flash size would leave a board that does not start."""
    if data[:1] != b"\xe9":
        raise SystemExit(f"{name}: not an ESP32 program")
    if struct.unpack_from("<H", data, 12)[0] != CHIP_ID[chip]:
        raise SystemExit(f"{name}: built for another chip than {chip}")
    if data[3] >> 4 != FLASH_CODE[flash_mb]:
        raise SystemExit(f"{name}: not built for {flash_mb} MB flash")


def check_table(data: bytes, name: str) -> None:
    parts = {}
    for i in range(0, len(data) - 31, 32):
        if data[i:i + 2] != b"\xaa\x50":
            break
        parts[data[i + 12:i + 28].split(b"\0")[0].decode()] = struct.unpack_from("<II", data, i + 4)
    if parts.get("ota_0") != (SLOT, SLOT_SIZE) or parts.get("seerfs", (0,))[0] != 0x160000 or parts.get("ota_1", (0,))[0] != 0x170000:
        raise SystemExit(f"{name}: not the OverSeer layout")


def add_build(env: str, chip: str, flash_mb: int) -> dict | None:
    src = BUILD / env
    files = [("bootloader", "bootloader.bin", 0x1000 if chip == "ESP32" else 0x0), ("partitions", "partitions.bin", 0x8000),
             ("otadata", "ota_data_initial.bin", 0xE000), ("firmware", "firmware.bin", SLOT)]
    if not all((src / f).is_file() for _, f, _ in files):
        return None
    dst = OUT / "firmware" / env
    dst.mkdir(parents=True)
    parts = []
    version = ""
    for role, file, offset in files:
        data = (src / file).read_bytes()
        name = f"{env}/{file}"
        if role in ("bootloader", "firmware"):
            check_image(data, name, chip, flash_mb)
        if role == "bootloader" and offset + len(data) > 0x8000:
            raise SystemExit(f"{name}: too large")
        if role == "partitions":
            check_table(data, name)
        if role == "firmware":
            if len(data) > SLOT_SIZE:
                raise SystemExit(f"{name}: does not fit into the launcher slot")
            version = data[48:80].split(b"\0")[0].decode("ascii", "replace")
        (dst / file).write_bytes(data)
        parts.append({"role": role, "path": f"generated/firmware/{env}/{file}", "offset": offset,
                      "size": len(data), "sha256": hashlib.sha256(data).hexdigest()})
    return {"chip": chip, "flashMB": flash_mb, "version": version, "parts": parts}


def git(*args: str) -> str:
    try:
        return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return ""


def build(require_all: bool) -> None:
    missing = [env for env, _, _ in BUILDS if not (BUILD / env / "firmware.bin").is_file()]
    if require_all and missing:  # Before the old files go
        raise SystemExit("Not built: " + ", ".join(missing))
    shutil.rmtree(OUT, ignore_errors=True)
    OUT.mkdir(parents=True)
    builds = {}
    for env, chip, flash_mb in BUILDS:
        entry = add_build(env, chip, flash_mb)
        if require_all and not entry:
            raise SystemExit(f"{env}: files are missing")
        if entry:
            builds[env] = entry
        print(f"  {'OK  ' if entry else 'NONE'} {env}" + (f"  {entry['parts'][3]['size'] // 1024} KB" if entry else "  not built"))

    whole, table = build_parts.build()  # What the launcher keeps on the SD card
    parts_name = build_parts.file_name(table)
    (OUT / parts_name).write_bytes(whole)
    parts = {"name": parts_name, "path": f"generated/{parts_name}", "size": len(whole), "sha256": hashlib.sha256(whole).hexdigest()}

    (OUT / "docs").mkdir()
    docs = []
    for path, title, group in DOCS:
        name = pathlib.Path(path).name
        shutil.copyfile(ROOT / path, OUT / "docs" / name)
        docs.append({"file": name, "source": path, "title": title, "group": group})
    shutil.copyfile(ROOT / "catalog" / "apps.json", OUT / "apps.json")

    version = re.search(r'RLP_FW_VERSION\s+"([^"]+)"', (ROOT / "firmware/configs/rlp_version.h").read_text()).group(1)
    (OUT / "manifest.json").write_text(json.dumps({
        "version": version, "commit": git("rev-parse", "--short", "HEAD"),
        "date": git("log", "-1", "--format=%cs") or datetime.date.today().isoformat(),
        "builds": builds, "parts": parts, "docs": docs}, indent=1), encoding="utf-8")
    print(f"site/generated: {len(builds)} of {len(BUILDS)} builds, {len(docs)} documents")


class Handler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, ".js": "text/javascript", ".md": "text/plain; charset=utf-8"}

    def end_headers(self) -> None:
        self.send_header("Cache-Control", "no-store")
        super().end_headers()


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--require-all", action="store_true", help="fail if something is not built")
    ap.add_argument("--serve", action="store_true", help="show the site on this computer")
    ap.add_argument("--no-build", action="store_true", help="with --serve: keep site/generated as it is")
    ap.add_argument("--port", type=int, default=8000)
    a = ap.parse_args()
    if not a.no_build:
        build(a.require_all)
    if a.serve:
        with http.server.ThreadingHTTPServer(("127.0.0.1", a.port), functools.partial(Handler, directory=str(SITE))) as srv:
            print(f"http://localhost:{a.port}  (Ctrl+C ends)")
            try:
                srv.serve_forever()
            except KeyboardInterrupt:
                pass


if __name__ == "__main__":
    main()
