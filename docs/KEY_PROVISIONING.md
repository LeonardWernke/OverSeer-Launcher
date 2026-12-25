# Key provisioning guide (OverSeer)

This guide explains how to create, trust, check, replace, and remove the firmware signing key on OverSeer.

## What the signing key is

The signing key is an ECDSA P-256 (`secp256r1`) key pair with two files:

- **`release_priv.pem` (private key):** Used only on your PC to sign firmware releases.
- **`release_pub.pem` (public key):** Placed on the ESP32 so the board can verify every firmware download before installing it.

With a trusted public key, the board installs only updates whose signature checks out. Without a key it cannot check who made an update: it warns, and installs only after **Install anyway** at the board.

## 1. Make a key pair offline

Run this command on a trusted PC, choosing a folder **outside** the Git repository (replace `<keys-dir>` with your own folder):

```bash
python scripts/sign_release.py --keygen --out-dir <keys-dir>
```

It prints a 16-character `key_id` (the SHA-256 prefix of the public key) and creates `release_priv.pem` and `release_pub.pem` in `<keys-dir>`.

## 2. Where the private key must never go

Never put `release_priv.pem` in:

- Any Git repository (even a private one)
- GitHub Releases or GitHub Actions CI
- The ESP32 flash or SD card
- Shared cloud drives, chat messages, or email

## 3. Back up the private key

Keep at least two **encrypted offline backups** of `release_priv.pem` (for example, an encrypted USB drive stored in a safe place). Only back up the folder after checking that the backup medium is offline and protected by a strong passphrase.

## 4. Stage the public key in the web UI

1. Connect your PC or phone to the same Wi-Fi network as the board.
2. Open `https://<device-ip>/` (shown on the LCD **Web access** screen and Home footer).
3. Your browser warns about the self-signed certificate. Compare the browser certificate fingerprint with **`Cert: AB:CD:...`** on the LCD **Web access** screen before continuing.
4. Enter the PIN shown on the LCD (**Settings > Connection > Web access**) and click **Unlock**.
5. Open the **Storage** tab, paste the contents of `release_pub.pem` into **Stage ECDSA P-256 Public Key**, and click **Stage Public Key**.

Staging writes `/storage/pending_pub.pem`. It does **not** trust the key yet.

## 5. Compare the 16-character fingerprint

On your PC, compute the SHA-256 fingerprint of the **canonical PEM bytes** (CR removed, outer whitespace trimmed, one trailing newline — see `firmware/core/update_manager/pem_text.h`):

```bash
python -c "import hashlib,pathlib; b=pathlib.Path('release_pub.pem').read_bytes().replace(b'\r',b'').strip()+b'\n'; print(hashlib.sha256(b).hexdigest()[:16])"
```

On the board's physical LCD, open **Settings > System > Launcher update** and read **`Pending Key FP:`**. Confirm all 16 hex characters match exactly.

## 6. Approve or reject on the LCD

- If all 16 characters match, tap **`Approve Key`** on the LCD **Settings > System > Launcher update** screen. The board moves any previous key to `/storage/release_pub.bak`, activates the new key at `/storage/release_pub.pem`, and increments the key version.
- If they do not match, tap **`Reject Key`** twice to delete the staged key.

## 7. Check with a test release

Build a signed test release bundle (outside Git):

```bash
python scripts/release.py \
  --version 2.0.1 \
  --build 201 \
  --channel stable \
  --key <keys-dir>/release_priv.pem \
  --notes "Test signed release."
```

Publish `release/` to your configured GitHub repository. On the board, open **REPOSITORY** and tap **Check**. When prompted, tap **UPDATE NOW** and confirm the board reports signature **`VERIFIED`**, boots the new slot cleanly, and marks the update **`COMMITTED`**.

## 8. Replacing the key

Use this order:

1. Generate a new key pair offline (`scripts/sign_release.py --keygen --out-dir <new-keys-dir>`).
2. Sign new releases with the new private key.
3. Stage the new `release_pub.pem` in the Web UI (**Storage**).
4. Compare all 16 hex characters on the LCD **Settings > System > Launcher update** screen against your PC output.
5. Tap **`Approve Key`** on the LCD. The old key moves to `/storage/release_pub.bak`.
6. Check with a test release signed by the new key.

**What happens to releases signed by the old key:** The board verifies updates against the single active `/storage/release_pub.pem` only. Once the new key is approved, any release signed by the old key fails with `INVALID_SIG` and is refused.

## 9. If the private key is lost or leaked

What the firmware supports today (`firmware/core/update_manager/crypto_verify.c`):

- **Lost private key:** Old firmware on the board keeps running. You can switch to a new key by generating a new key pair offline, staging its `release_pub.pem`, and tapping **`Approve Key`** on the physical LCD. The board does not require the old key to sign a replacement.
- **Remove a key without a new one:** **Settings > System > Launcher update > Remove key**. The board refuses that key from then on, and launcher updates install unchecked, after a warning, until you approve another.
- **Leaked private key:** Generate a new key pair offline, stage the new public key, and tap **`Approve Key`** on the LCD right away so the leaked key is no longer active.

**What is missing in the code today:**

- There is **no** LCD button, Web API endpoint, or signed revocation-list update wired to `rlp_crypto_revoke_key()`. You cannot add a leaked key to NVS `rlp_keys/revoked` at runtime without changing firmware.
- There is no signed change from one key to the next: a new key always needs **`Approve Key`** at the board.
- The board trusts only **one** active public key at a time (no multi-key ring or M-of-N approval).
- Because flash encryption is off, anyone with physical flash access can read or replace `/storage/release_pub.pem` directly.

## 10. Wiping the board before selling or giving it away

On the physical LCD only (never available in the Web UI):

1. Open **Settings > Security**.
2. Tap **Erase** beside **Wipe device**.
3. Read the warning toast (`Tap again: erases settings, keys, files`) and tap again within 3 seconds.

The wipe refuses to run while a firmware download is active. It stops the Web UI and Wi-Fi, shows **`Wiping...`**, erases and verifies the `nvs` and `seerfs` partitions and the installed app with its data, and restarts. It does **not** touch `otadata`, the launcher (`ota_0`), `phy_init`, or the SD card. Remove or wipe any SD card separately.

After reboot, the board starts fresh: touch calibration runs, no Wi-Fi networks are saved, no trusted signing key is present, and a new TLS certificate is generated on first Wi-Fi connection.

## Secure boot and flash encryption

These ESP32 hardware features are **not enabled**:

- **What they would add on `ESP32-D0WD-V3`:** Secure Boot v2 verifies the bootloader and app signature in ROM/hardware before running code, blocking unsigned firmware flashed over USB/UART or SPI. Flash encryption encrypts flash contents (firmware, NVS Wi-Fi credentials, GitHub PAT, and TLS private key) with a hardware key and enables NVS encryption.
- **Irreversible eFuses:** Enabling either feature burns permanent one-time **eFuses** inside the ESP32 chip. That change cannot be undone.
- **What could go wrong:** Losing the signing key, burning the wrong key, or flashing a mismatched bootloader/config can permanently lock out the chip. Serial debugging and unsigned flashing stop working.
- **Current status:** Both remain **OFF** on OverSeer. Because flash is unencrypted, anyone with physical access to the board can read flash contents directly.
- **Secrets vault:** encrypts saved passwords, the GitHub token, the web PIN and the TLS private key without burning eFuses. It is off by default. It does not protect the trusted signing key and does not stop a changed launcher or bootloader. See [Security model](SECURITY_MODEL.md#secrets-vault).
