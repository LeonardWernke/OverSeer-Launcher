#!/usr/bin/env python3
"""Generate verified OverSeer manifest.json (with optional ECDSA P-256 .sig)."""

import argparse
import hashlib
import json
import subprocess
import sys
from pathlib import Path
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True, help="Path to ESP32 app firmware.bin (NOT merged 0x0)")
    ap.add_argument("--version", required=True, help="Semver version e.g. 2.1.0")
    ap.add_argument("--build", type=int, required=True, help="Monotonic build number")
    ap.add_argument("--board", default="ESP32-2432S024R")
    ap.add_argument("--hw-rev-min", type=int, default=0)
    ap.add_argument("--hw-rev-max", type=int, default=399)
    ap.add_argument("--min-fw", default="1.0.0")
    ap.add_argument("--min-bl", type=int, default=1)
    ap.add_argument("--channel", choices=["stable", "beta", "dev"], default="stable")
    ap.add_argument("--key", help="Optional ECDSA P-256 private PEM to generate <bin>.sig")
    ap.add_argument("--sig", help="Name of the signature file (default: <bin>.sig)")
    ap.add_argument("--out", default="manifest.json")
    args = ap.parse_args()

    bin_path = Path(args.bin)
    raw = bin_path.read_bytes()
    assert raw[0] == 0xE9, f"Not a valid ESP32 image (magic={hex(raw[0])})"
    assert len(raw) <= 0x150000, f"Binary exceeds ota_0 home slot (1344 KB): {len(raw)} bytes"
    sha = hashlib.sha256(raw).hexdigest()

    sig_name = ""
    key_id = ""
    if args.key:
        sig_path = bin_path.with_name(args.sig or bin_path.name + ".sig")
        sign_script = Path(__file__).resolve().parent / "sign_release.py"
        subprocess.check_call([sys.executable, str(sign_script),
                               "--key", args.key, "--bin", str(bin_path), "--out", str(sig_path)])
        sig_name = sig_path.name
        priv = serialization.load_pem_private_key(Path(args.key).read_bytes(), password=None)
        pub = priv.public_key()
        pub_pem = pub.public_bytes(serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo)
        pub.verify(sig_path.read_bytes(), raw, ec.ECDSA(hashes.SHA256()))
        key_id = hashlib.sha256(pub_pem).hexdigest()[:16]

    manifest = {
        "version": args.version,
        "build_number": args.build,
        "target_board": args.board,
        "hw_rev_min": args.hw_rev_min,
        "hw_rev_max": args.hw_rev_max,
        "min_fw_version": args.min_fw,
        "min_bootloader_major": args.min_bl,
        "channel": args.channel,
        "alg": "ECDSA-P256-SHA256",
        "key_id": key_id,
        "binary_filename": bin_path.name,
        "binary_size": len(raw),
        "sha256": sha,
        "signature_filename": sig_name,
    }
    Path(args.out).write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"Wrote {args.out} (sha256={sha[:16]}..., size={len(raw)} B, sig={sig_name or 'none'}, key_id={key_id or 'none'})")


if __name__ == "__main__":
    main()
