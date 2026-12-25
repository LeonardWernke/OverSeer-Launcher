# Firmware release guide — OverSeer

## Release pipeline
`SOURCE -> BUILD -> TEST -> MANIFEST -> HASH -> SIGN -> RELEASE BUNDLE -> DEVICE VALIDATION`

## 1. One-time offline signing keypair
Generate your ECDSA P-256 (`secp256r1`) keypair **outside the Git repository** (never commit `release_priv.pem`, never upload it to CI, never copy it to the ESP32). Replace `<keys-dir>` with your own offline folder:
```bash
python scripts/sign_release.py --keygen --out-dir <keys-dir>
```
This outputs:
- `release_priv.pem` — keep offline and backed up securely.
- `release_pub.pem` — public key staged onto the device and approved on the LCD.

For full key lifecycle, backup, rotation, and wipe instructions, see [KEY_PROVISIONING.md](KEY_PROVISIONING.md).

## 2. Build a signed release bundle
```bash
python scripts/release.py \
  --version 2.0.0 \
  --build 200 \
  --channel stable \
  --key <keys-dir>/release_priv.pem \
  --notes "OverSeer Foundation v1.0 release."
```
Produces `release/` (gitignored):
```text
release/
  firmware.bin
  bootloader.bin
  manifest.json
  firmware.bin.sig
  release_pub.pem
  SHA256SUMS
  RELEASE_NOTES.md
```
`scripts/release.py` automatically:
1. Compiles `firmware.bin` (skip with `--skip-build`).
2. Runs `scripts/host_tests.py` (enforces hard **<= 95%** OTA budget, warn **>= 92%**).
3. Verifies `0xE9` ESP32 app magic, `<= 1.75 MB`, and SHA-256.
4. Signs `firmware.bin` with ECDSA P-256 (`SHA-256`, ASN.1 DER) and self-verifies `.sig`.
5. Aborts if any filename contains `priv` or any file contains `PRIVATE KEY`.
6. Generates `SHA256SUMS` and `RELEASE_NOTES.md`.

`bootloader.bin` is not used by updates. `scripts/check_board.py` compares a board with it.

## 3. Publish to GitHub 
Never publish ESP-IDF builds to the separate `RLPhantom24` Arduino repo.
```bash
gh release create v2.0.0 \
  release/firmware.bin \
  release/bootloader.bin \
  release/manifest.json \
  release/firmware.bin.sig \
  release/release_pub.pem \
  release/SHA256SUMS \
  --title "OverSeer v2.0.0" \
  --notes-file release/RELEASE_NOTES.md
```

## 4. Device key provisioning & OTA verification
1. Open the device Web UI (`https://<device-ip>/`), compare the browser certificate fingerprint with `Cert: AB:CD:...` on the LCD **Web access** screen, and unlock with the 6-digit PIN from **Web access** (no longer printed on serial).
2. Upload `release_pub.pem` under **Storage -> Stage ECDSA P-256 Public Key** (writes `/storage/pending_pub.pem` atomically; does **not** trust it yet).
3. On the physical ESP32 LCD, open **Settings > System > Launcher update**, verify the 16-hex SHA-256 fingerprint of the canonical PEM matches your PC computation (see [KEY_PROVISIONING.md](KEY_PROVISIONING.md)), and tap **`Approve Key`** (or **`Reject Key`** to discard).
4. Under **REPOSITORY**, configure `Owner=<your account>`, `Repo=OverSeer`, `Branch=main`, `Channel=stable`.
5. Tap **Check** — the device never auto-installs without explicit **`UPDATE NOW`**.

## 5. CI workflow (`.github/workflows/ci.yml`)
Ordinary GitHub Actions CI runs `scripts/host_tests.py`, `scripts/ota_drill.py --self-test`, compiles and runs the pure C unit tests (`test_core_logic`, `test_boot_logic`, `test_manifest_logic`, `test_ui_text`, `test_eye_render`, `test_pem_text`, `test_web_tls_logic`) via `gcc -std=gnu11 -Wall -Wextra -Werror`, builds `firmware.bin`, enforces the 78% OTA budget, and uploads an **unsigned** CI artifact bundle. Private signing keys never touch ordinary CI jobs; perform signing offline (or in a separate protected environment with explicit human approval).
