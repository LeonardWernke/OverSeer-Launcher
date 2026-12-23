#!/usr/bin/env python3
"""ECDSA P-256 (secp256r1) release signing helper for OverSeer.

Usage:
  python sign_release.py --keygen --out-dir <private folder>
  python sign_release.py --key <priv.pem> --bin firmware.bin --out firmware.bin.sig

Never commit release_priv.pem to Git or store it on the ESP32!
Only release_pub.pem is staged to /storage/pending_pub.pem and approved on the LCD.
"""

import argparse
import hashlib
from pathlib import Path
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec


def key_id_from_pub_pem(pub_pem: bytes) -> str:
    return hashlib.sha256(pub_pem).hexdigest()[:16]


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--keygen", action="store_true")
    ap.add_argument("--out-dir", default="keys")
    ap.add_argument("--key")
    ap.add_argument("--bin")
    ap.add_argument("--out")
    ap.add_argument("--app", action="store_true", help="Sign a third-party app (0x3CB000 limit instead of 0x150000)")
    ap.add_argument("--allow-raw", action="store_true", help="Allow signing non-0xE9 payloads (tests only)")
    args = ap.parse_args()

    if args.keygen:
        d = Path(args.out_dir)
        d.mkdir(parents=True, exist_ok=True)
        priv = ec.generate_private_key(ec.SECP256R1())
        priv_pem = priv.private_bytes(
            serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption())
        pub_pem = priv.public_key().public_bytes(
            serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo)
        (d / "release_priv.pem").write_bytes(priv_pem)
        (d / "release_pub.pem").write_bytes(pub_pem)
        print(f"Generated ECDSA P-256 keypair in {d}")
        print(f"  key_id (SHA-256 prefix): {key_id_from_pub_pem(pub_pem)}")
        print("  KEEP release_priv.pem PRIVATE & OFFLINE!")
        return

    assert args.key and args.bin and args.out, "Specify --key, --bin, and --out"
    priv = serialization.load_pem_private_key(Path(args.key).read_bytes(), password=None)
    assert isinstance(priv, ec.EllipticCurvePrivateKey) and isinstance(priv.curve, ec.SECP256R1), \
        "Signing key must be ECDSA P-256 (secp256r1)!"

    payload = Path(args.bin).read_bytes()
    if not args.allow_raw:
        assert len(payload) > 0x30 and payload[0] == 0xE9, \
            f"Refusing to sign non-ESP32 app image (magic={hex(payload[0]) if payload else 'empty'})"
        max_sz = 0x3CB000 if args.app else 0x150000
        label = "space for a large app (3884 KB)" if args.app else "ota_0 home slot (1344 KB)"
        assert len(payload) <= max_sz, f"Binary exceeds {label}: {len(payload)} B"

    sig = priv.sign(payload, ec.ECDSA(hashes.SHA256()))
    # Immediate self-verification before writing signature artifact
    pub = priv.public_key()
    pub.verify(sig, payload, ec.ECDSA(hashes.SHA256()))
    pub_pem = pub.public_bytes(serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo)

    Path(args.out).write_bytes(sig)
    print(f"Wrote & verified DER signature {args.out} ({len(sig)} B, key_id={key_id_from_pub_pem(pub_pem)})")


if __name__ == "__main__":
    main()
