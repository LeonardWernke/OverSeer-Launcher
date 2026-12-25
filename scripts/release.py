#!/usr/bin/env python3
"""Unified reproducible release pipeline for OverSeer.

SOURCE -> BUILD -> TEST -> MANIFEST -> HASH -> SIGN -> RELEASE BUNDLE

Outputs release/:
  firmware.bin
  bootloader.bin         (for scripts/check_board.py, not used by updates)
  manifest.json
  parts-ID.bin           (what the launcher keeps on the SD card. Boards download it: every release needs it)
  firmware.bin.sig      (when --key provided)
  release_pub.pem        (when --key provided; NEVER release_priv.pem!)
  SHA256SUMS
  RELEASE_NOTES.md
"""

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
from pathlib import Path

import build_parts
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec

ROOT = Path(__file__).resolve().parents[1]
BIN_SRC = ROOT / ".pio" / "build" / "cyd_2432s024r_phase1" / "firmware.bin"
PIO_EXE = Path.home() / ".pio-venv" / "Scripts" / "pio.exe"
# Build, name of the board in the manifest, start of the file names. Launchers for an ESP32 with a screen take
# every .bin and .sig file with "overseer" or "core" in its name, so these files must be called something else.
MORE = [
    ("esp32s3", "ESP32-S3", "esp32-s3"),
    ("headless", "ESP32-HEADLESS", "esp32-headless"),
    ("headless_s3", "ESP32-S3-HEADLESS", "esp32-s3-headless"),
]
DRILL_MARKER = b"RLP_DRILL_BUILD"


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", default="2.5.0")
    ap.add_argument("--build", type=int, default=250)
    ap.add_argument("--channel", choices=["stable", "beta", "dev"], default="stable")
    ap.add_argument("--key", help="Path to offline ECDSA P-256 private PEM (never copied to release/)")
    ap.add_argument("--out-dir", default=str(ROOT / "release"))
    ap.add_argument("--skip-build", action="store_true")
    ap.add_argument("--all-boards", action="store_true", help="also the ESP32-S3 and the boards without a screen; build them first")
    ap.add_argument("--notes", default="OverSeer Foundation release bundle.")
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    # 1. Build firmware (unless --skip-build)
    if not args.skip_build:
        pio = str(PIO_EXE) if PIO_EXE.is_file() else (shutil.which("pio") or "pio")
        subprocess.check_call([pio, "run"], cwd=str(ROOT))

    assert BIN_SRC.is_file(), f"Missing built binary: {BIN_SRC}"

    # Refuse to package any fault-injection drill build
    if DRILL_MARKER in BIN_SRC.read_bytes():
        print(f"ABORT: refusing to package drill firmware containing {DRILL_MARKER.decode()}: {BIN_SRC}",
              file=sys.stderr)
        return 1

    # Devices reject an image whose embedded version differs from the manifest. A generated
    # sdkconfig.<env> can still override PROJECT_VER, so check the binary itself.
    embedded = BIN_SRC.read_bytes()[0x30:0x50].split(b"\x00", 1)[0].decode("ascii", "replace")
    if embedded != args.version:
        print(f"ABORT: firmware.bin embeds version {embedded!r}, expected {args.version!r}. "
              "Set PROJECT_VER in CMakeLists.txt, delete the generated sdkconfig.<env>, and rebuild.", file=sys.stderr)
        return 1
    # 2. Run automated host tests (enforces hard 78% OTA budget + invariants)
    subprocess.check_call([sys.executable, str(ROOT / "scripts" / "host_tests.py")], cwd=str(ROOT))

    # 3. Copy firmware.bin into release bundle
    fw_dst = out_dir / "firmware.bin"
    shutil.copy2(BIN_SRC, fw_dst)
    # Not used by updates: scripts/check_board.py compares a board with it
    shutil.copy2(BIN_SRC.with_name("bootloader.bin"), out_dir / "bootloader.bin")

    # The launcher looks for exactly this name. "overseer" in it would make older launchers take it for a launcher.
    whole, table = build_parts.build()
    parts_name = build_parts.file_name(table)
    assert "overseer" not in parts_name and "core" not in parts_name
    assert parts_name.encode() in BIN_SRC.read_bytes(), f"ABORT: firmware.bin does not want {parts_name}. Build it again."
    (out_dir / parts_name).write_bytes(whole)

    # 4. Generate manifest + optional detached ECDSA P-256 signature
    cmd = [
        sys.executable, str(ROOT / "scripts" / "generate_manifest.py"),
        "--bin", str(fw_dst),
        "--version", args.version,
        "--build", str(args.build),
        "--channel", args.channel,
        "--out", str(out_dir / "manifest.json"),
    ]
    if args.key:
        key_path = Path(args.key)
        assert key_path.is_file(), f"Signing key not found: {key_path}"
        cmd += ["--key", str(key_path)]
    subprocess.check_call(cmd, cwd=str(ROOT))

    # 5. Export ONLY public key (never private key!) and double-verify signature
    if args.key:
        priv = serialization.load_pem_private_key(Path(args.key).read_bytes(), password=None)
        pub = priv.public_key()
        pub_pem = pub.public_bytes(serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo)
        (out_dir / "release_pub.pem").write_bytes(pub_pem)
        sig_path = out_dir / "firmware.bin.sig"
        pub.verify(sig_path.read_bytes(), fw_dst.read_bytes(), ec.ECDSA(hashes.SHA256()))

    # The same for the other kinds of boards
    for env, board, name in MORE if args.all_boards else []:
        src = ROOT / ".pio" / "build" / env / "firmware.bin"
        assert src.is_file(), f"Not built: {env}"
        blob = src.read_bytes()
        assert DRILL_MARKER not in blob, f"ABORT: drill firmware: {env}"
        assert blob[0x30:0x50].split(b"\x00", 1)[0].decode("ascii", "replace") == args.version, f"ABORT: {env} has another version"
        dst = out_dir / f"{name}.fw"
        shutil.copy2(src, dst)
        cmd = [sys.executable, str(ROOT / "scripts" / "generate_manifest.py"), "--bin", str(dst), "--version", args.version,
               "--build", str(args.build), "--channel", args.channel, "--board", board, "--sig", f"{name}.fwsig", "--out", str(out_dir / f"{name}.json")]
        subprocess.check_call(cmd + (["--key", args.key] if args.key else []), cwd=str(ROOT))
        if args.key:
            pub.verify((out_dir / f"{name}.fwsig").read_bytes(), blob, ec.ECDSA(hashes.SHA256()))

    # 6. Write RELEASE_NOTES.md
    man = json.loads((out_dir / "manifest.json").read_text())
    (out_dir / "RELEASE_NOTES.md").write_text(
        f"# OverSeer v{args.version} (build {args.build})\n\n"
        f"{args.notes}\n\n"
        f"- Target board: `{man['target_board']}`\n"
        f"- Channel: `{man['channel']}`\n"
        f"- Binary size: `{man['binary_size']} B` ({100.0 * man['binary_size'] / 0x150000:.1f}% of `ota_0`)\n"
        f"- SHA-256: `{man['sha256']}`\n"
        f"- Signing algorithm: `{man['alg']}`\n"
        f"- Signing key_id: `{man['key_id'] or 'unsigned'}`\n"
    )

    # 7. Write SHA256SUMS across all release artifacts (verify zero private key leakage)
    priv_marker = b""
    if args.key:
        raw_priv = Path(args.key).read_bytes().splitlines()
        if len(raw_priv) >= 2:
            priv_marker = raw_priv[1].strip()  # First base64 line of actual private key
    sums = []
    for p in sorted(out_dir.iterdir()):
        if p.is_file() and p.name != "SHA256SUMS":
            assert "priv" not in p.name.lower(), f"ABORT: private key name detected in release/: {p.name}"
            blob = p.read_bytes()
            if p.suffix not in (".bin", ".fw"):
                assert b"PRIVATE KEY" not in blob, f"ABORT: PRIVATE KEY header found in {p.name}"
            if priv_marker and len(priv_marker) >= 16:
                assert priv_marker not in blob, f"ABORT: private key material found in {p.name}"
            sums.append(f"{sha256_file(p)}  {p.name}")
    (out_dir / "SHA256SUMS").write_text("\n".join(sums) + "\n")

    print(f"=== Release bundle ready: {out_dir} ===")
    for p in sorted(out_dir.iterdir()):
        print(f"  {p.name:20s} {p.stat().st_size:8d} B")
    return 0


if __name__ == "__main__":
    sys.exit(main())
