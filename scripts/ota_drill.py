#!/usr/bin/env python3
"""Operator-run hardware reliability drills for OverSeer (ESP32, 4 MB dual-OTA).

Requires Python 3.12+, pyserial (for serial capture/RTS reset), and esptool.py v4.11
passed via --esptool for flash operations. Standard library only otherwise.
"""

from __future__ import annotations

import argparse
import dataclasses
import getpass
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import ssl
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
import zlib

# Partition layout from partitions/partitions_launcher_4mb.csv
FLASH_SIZE = 0x400000  # 4,194,304 bytes
OTADATA_OFFSET = 0x00E000
OTADATA_SIZE = 0x002000
OTADATA_SECTOR_SIZE = 0x001000
OTADATA_SECTORS = (OTADATA_OFFSET, OTADATA_OFFSET + OTADATA_SECTOR_SIZE)

SLOT_LAYOUT: dict[int, tuple[int, int, str]] = {
    0: (0x010000, 0x150000, "ota_0"),
    1: (0x170000, 0x290000, "ota_1"),
}

# Explicit never-write regions (bootloader, partition table, NVS, phy_init, seerfs)
PROTECTED_REGIONS: tuple[tuple[int, int, str], ...] = (
    (0x000000, 0x008000, "bootloader"),
    (0x008000, 0x001000, "partition_table"),
    (0x009000, 0x004000, "nvs"),
    (0x00D000, 0x001000, "phy_init"),
    (0x160000, 0x010000, "seerfs"),
)

# ESP-IDF 5.5 esp_ota_img_states_t values
ESP_OTA_IMG_NEW = 0x0
ESP_OTA_IMG_PENDING_VERIFY = 0x1
ESP_OTA_IMG_VALID = 0x2
ESP_OTA_IMG_INVALID = 0x3
ESP_OTA_IMG_ABORTED = 0x4
ESP_OTA_IMG_UNDEFINED = 0xFFFFFFFF

OTA_STATE_NAMES: dict[int, str] = {
    ESP_OTA_IMG_NEW: "ESP_OTA_IMG_NEW",
    ESP_OTA_IMG_PENDING_VERIFY: "ESP_OTA_IMG_PENDING_VERIFY",
    ESP_OTA_IMG_VALID: "ESP_OTA_IMG_VALID",
    ESP_OTA_IMG_INVALID: "ESP_OTA_IMG_INVALID",
    ESP_OTA_IMG_ABORTED: "ESP_OTA_IMG_ABORTED",
    ESP_OTA_IMG_UNDEFINED: "ESP_OTA_IMG_UNDEFINED",
}

OTA_SELECT_ENTRY_FMT = "<I20sII"
OTA_SELECT_ENTRY_SIZE = 32  # struct.calcsize("<I20sII")
DRILL_MARKER = b"RLP_DRILL_BUILD"
DRILL_MARKER_STR = "RLP_DRILL_BUILD"

DEFAULT_ESPTOOL_BAUD = 460800
DEFAULT_SERIAL_BAUD = 115200
DEFAULT_ESPTOOL_TIMEOUT_S = 180
DEFAULT_HTTP_TIMEOUT_S = 10

CALIBRATION_NOTICE = (
    "NOTE: Booting runs 4-point touch calibration only when no usable calibration is saved in NVS. "
    "If prompted, tap the four targets on the LCD (or hold BOOT for 3 s while running to recalibrate) "
    "so the device reaches RUNNING and starts the Web UI."
)

_PIN_LINE_RE = re.compile(r"(WebAdminPIN=)(\d{4,8})")
_SLOT_RE = re.compile(r"\bslot=(ota_[01])\(\d+%\)")
_DIAG_RE = re.compile(r"\bdiag:\s+Health=(\S+)\s+Gate=(\S+)")
_GATE_FAIL_RE = re.compile(
    r"PENDING_VERIFY health gate FAILED|Triggering ESP-IDF automatic rollback"
)
_CRASH_RE = re.compile(
    r"Guru Meditation Error|abort\(\) was called|assert failed|"
    r"Task watchdog got triggered|Interrupt wdt timeout|Backtrace:"
)
_DL_PROGRESS_RE = re.compile(r"Download (\d{1,3})%")
_TXN_ABORT_RE = re.compile(r"Recovered OTA txn:\s+(\S+)\s+->\s+ABORTED")
_RECOVERY_SAFE_RE = re.compile(r"RECOVERY MODE:|SAFE MODE active")
# Logged only on the normal boot path, after recovery and safe mode have been ruled out
_NORMAL_BOOT_RE = re.compile(r"net: Wi-Fi STA initialized")


@dataclasses.dataclass(frozen=True)
class OtaSelectEntry:
    sector: int
    offset: int
    ota_seq: int
    seq_label: bytes
    ota_state: int
    crc: int
    expected_crc: int
    crc_valid: bool
    bootable: bool

    @property
    def slot(self) -> int | None:
        if not self.crc_valid:
            return None
        return (self.ota_seq - 1) % 2

    @property
    def state_name(self) -> str:
        return OTA_STATE_NAMES.get(self.ota_state, f"0x{self.ota_state:08X}")


@dataclasses.dataclass(frozen=True)
class OtaDataInfo:
    entries: tuple[OtaSelectEntry, OtaSelectEntry]
    active_entry: OtaSelectEntry | None
    active_slot: int
    has_valid_entry: bool
    max_crc_valid_seq: int
    target_sector: int

    @property
    def target_sector_offset(self) -> int:
        return OTADATA_SECTORS[self.target_sector]


@dataclasses.dataclass(frozen=True)
class DrillPlan:
    otadata: OtaDataInfo
    inactive_slot: int
    slot_offset: int
    slot_size: int
    slot_name: str
    image_size: int
    new_seq: int
    otadata_sector_offset: int
    otadata_entry_bytes: bytes
    otadata_sector_bytes: bytes


# ---------------------------------------------------------------------------
# Pure functions (tested by --self-test without hardware)
# ---------------------------------------------------------------------------

def ota_select_crc(ota_seq: int) -> int:
    """Compute ESP-IDF 5.5 esp_rom_crc32_le(UINT32_MAX, &ota_seq, 4)."""
    if not (0 <= ota_seq <= 0xFFFFFFFF):
        raise ValueError(f"ota_seq out of uint32 range: {ota_seq}")
    seq_bytes = struct.pack("<I", ota_seq)
    return zlib.crc32(seq_bytes, 0xFFFFFFFF) & 0xFFFFFFFF


def build_otadata_entry(ota_seq: int, ota_state: int = ESP_OTA_IMG_NEW) -> bytes:
    """Build a 32-byte esp_ota_select_entry_t matching ESP-IDF 5.5."""
    if ota_seq in (0, 0xFFFFFFFF) or not (0 < ota_seq < 0xFFFFFFFF):
        raise ValueError(f"Invalid ota_seq: {ota_seq}")
    if not (0 <= ota_state <= 0xFFFFFFFF):
        raise ValueError(f"Invalid ota_state: {ota_state}")
    crc = ota_select_crc(ota_seq)
    entry = struct.pack(OTA_SELECT_ENTRY_FMT, ota_seq, b"\xff" * 20, ota_state, crc)
    if len(entry) != OTA_SELECT_ENTRY_SIZE:
        raise AssertionError(f"Unexpected entry length: {len(entry)}")
    return entry


def build_otadata_sector(ota_seq: int, ota_state: int = ESP_OTA_IMG_NEW) -> bytes:
    """Build a 4 KB otadata sector starting with esp_ota_select_entry_t, 0xFF-padded."""
    entry = build_otadata_entry(ota_seq, ota_state)
    return entry + b"\xff" * (OTADATA_SECTOR_SIZE - len(entry))


def parse_otadata_entry(raw: bytes, sector: int) -> OtaSelectEntry:
    """Parse a 32-byte esp_ota_select_entry_t from sector 0 or 1."""
    if sector not in (0, 1):
        raise ValueError(f"Invalid otadata sector index: {sector}")
    if len(raw) < OTA_SELECT_ENTRY_SIZE:
        raise ValueError(f"otadata entry too short: {len(raw)} bytes")
    ota_seq, seq_label, ota_state, crc = struct.unpack(
        OTA_SELECT_ENTRY_FMT, raw[:OTA_SELECT_ENTRY_SIZE]
    )
    expected_crc = ota_select_crc(ota_seq)
    crc_valid = ota_seq not in (0, 0xFFFFFFFF) and crc == expected_crc
    bootable = crc_valid and ota_state not in (ESP_OTA_IMG_INVALID, ESP_OTA_IMG_ABORTED)
    return OtaSelectEntry(
        sector=sector,
        offset=OTADATA_SECTORS[sector],
        ota_seq=ota_seq,
        seq_label=seq_label,
        ota_state=ota_state,
        crc=crc,
        expected_crc=expected_crc,
        crc_valid=crc_valid,
        bootable=bootable,
    )


def parse_otadata(data: bytes) -> OtaDataInfo:
    """Parse the 8 KB otadata partition and choose the active slot and safe write sector."""
    if len(data) != OTADATA_SIZE:
        raise ValueError(f"Expected {OTADATA_SIZE} bytes of otadata, got {len(data)}")
    e0 = parse_otadata_entry(data[0:OTA_SELECT_ENTRY_SIZE], 0)
    e1 = parse_otadata_entry(
        data[OTADATA_SECTOR_SIZE : OTADATA_SECTOR_SIZE + OTA_SELECT_ENTRY_SIZE], 1
    )

    bootable = [e for e in (e0, e1) if e.bootable]
    crc_valid_entries = [e for e in (e0, e1) if e.crc_valid]
    max_seq = max((e.ota_seq for e in crc_valid_entries), default=0)

    if len(bootable) == 2:
        # ESP-IDF selects the higher sequence; tie prefers sector 0.
        active = e0 if e0.ota_seq >= e1.ota_seq else e1
        active_slot = (active.ota_seq - 1) % 2
        target_sector = 1 - active.sector
        has_valid = True
    elif len(bootable) == 1:
        active = bootable[0]
        active_slot = (active.ota_seq - 1) % 2
        target_sector = 1 - active.sector
        has_valid = True
    else:
        active = None
        active_slot = 0  # ESP-IDF default boot slot when otadata has no valid entry
        has_valid = False
        if len(crc_valid_entries) == 1:
            target_sector = 1 - crc_valid_entries[0].sector
        else:
            target_sector = 0

    return OtaDataInfo(
        entries=(e0, e1),
        active_entry=active,
        active_slot=active_slot,
        has_valid_entry=has_valid,
        max_crc_valid_seq=max_seq,
        target_sector=target_sector,
    )


def choose_next_seq(max_current_seq: int, target_slot: int) -> int:
    """Return a sequence number strictly greater than max_current_seq for target_slot."""
    if target_slot not in (0, 1):
        raise ValueError(f"Invalid target slot: {target_slot}")
    seq = max_current_seq + 1
    if (seq - 1) % 2 != target_slot:
        seq += 1
    if seq == 0 or seq >= 0xFFFFFFFF:
        raise ValueError(f"Computed ota_seq out of range: {seq}")
    return seq


def validate_write_range(offset: int, length: int, allow_otadata: bool = False) -> None:
    """Refuse any flash write outside ota_0, ota_1, or (if allowed) one otadata sector."""
    if length <= 0:
        raise ValueError(f"Write length must be positive, got {length}")
    end = offset + length
    if offset < 0 or end > FLASH_SIZE:
        raise ValueError(f"Write range 0x{offset:06X}..0x{end:06X} exceeds 4 MB flash")

    for p_off, p_len, p_name in PROTECTED_REGIONS:
        p_end = p_off + p_len
        if offset < p_end and end > p_off:
            raise ValueError(
                f"Refusing write overlapping protected region '{p_name}' "
                f"(0x{p_off:06X}..0x{p_end:06X})"
            )

    for s_off, s_len, _ in SLOT_LAYOUT.values():
        if offset >= s_off and end <= s_off + s_len:
            return

    if allow_otadata:
        for sec_off in OTADATA_SECTORS:
            if offset == sec_off and length == OTADATA_SECTOR_SIZE:
                return

    raise ValueError(
        f"Refusing write outside allowed OTA regions: offset=0x{offset:06X} len=0x{length:X}"
    )


def validate_drill_image(data: bytes) -> None:
    """Ensure DRILL_BIN is non-empty, fits in an OTA slot, and carries RLP_DRILL_BUILD."""
    max_slot = SLOT_LAYOUT[0][1]
    if not data:
        raise ValueError("Drill image is empty")
    if len(data) > max_slot:
        raise ValueError(
            f"Drill image size {len(data)} B exceeds OTA slot size {max_slot} B"
        )
    if DRILL_MARKER not in data:
        raise ValueError(f"Drill image missing required marker {DRILL_MARKER!r}")


def plan_rollback(otadata_bytes: bytes, drill_image: bytes) -> DrillPlan:
    """Build a complete non-destructive rollback drill write plan."""
    validate_drill_image(drill_image)
    info = parse_otadata(otadata_bytes)
    inactive_slot = 1 - info.active_slot
    slot_offset, slot_size, slot_name = SLOT_LAYOUT[inactive_slot]
    new_seq = choose_next_seq(info.max_crc_valid_seq, inactive_slot)
    entry = build_otadata_entry(new_seq, ESP_OTA_IMG_NEW)
    sector = entry + b"\xff" * (OTADATA_SECTOR_SIZE - len(entry))

    validate_write_range(slot_offset, len(drill_image), allow_otadata=False)
    validate_write_range(info.target_sector_offset, len(sector), allow_otadata=True)

    return DrillPlan(
        otadata=info,
        inactive_slot=inactive_slot,
        slot_offset=slot_offset,
        slot_size=slot_size,
        slot_name=slot_name,
        image_size=len(drill_image),
        new_seq=new_seq,
        otadata_sector_offset=info.target_sector_offset,
        otadata_entry_bytes=entry,
        otadata_sector_bytes=sector,
    )


def redact_pin(text: str, pin: str | None = None) -> str:
    """Redact WebAdminPIN digits in logs and console output."""
    out = _PIN_LINE_RE.sub(r"\1[REDACTED]", text)
    if pin:
        out = out.replace(pin, "[REDACTED]")
    return out


def download_progress(line: str) -> int | None:
    """Return the percentage from a firmware 'Download N%' log line."""
    match = _DL_PROGRESS_RE.search(line)
    return int(match.group(1)) if match else None


def normalize_cert_fp(value: str) -> str:
    """Normalize a hex SHA-256 certificate fingerprint (colons/spaces/case optional).

    Requires at least 8 bytes (16 hex digits) and at most 32 bytes (64 hex digits).
    """
    cleaned = value.replace(":", "").replace(" ", "").strip().lower()
    if not cleaned or any(ch not in "0123456789abcdef" for ch in cleaned):
        raise ValueError("Certificate fingerprint must be hexadecimal (colons optional)")
    if len(cleaned) % 2 != 0:
        raise ValueError("Certificate fingerprint must have an even number of hex digits")
    if len(cleaned) < 16:
        raise ValueError("Certificate fingerprint prefix must be at least 8 bytes (16 hex chars)")
    if len(cleaned) > 64:
        raise ValueError("Certificate fingerprint must be at most 32 bytes (64 hex chars)")
    return cleaned


def cert_fp_matches(der_bytes: bytes, expected_fp: str) -> tuple[bool, str]:
    """Compare SHA-256(cert DER) against expected full fingerprint or >=8-byte prefix."""
    want = normalize_cert_fp(expected_fp)
    actual = hashlib.sha256(der_bytes).hexdigest()
    return actual.startswith(want), actual


def _check_orig_slot_healthy(log_tail: str, orig_slot: int) -> tuple[bool, int | None, list[str]]:
    """Verify orig_slot booted cleanly with Health=HEALTHY and Gate=PASS."""
    reasons: list[str] = []
    orig_label = f"ota_{orig_slot}"
    drill_label = f"ota_{1 - orig_slot}"

    slot_matches = list(_SLOT_RE.finditer(log_tail))
    orig_matches = [m for m in slot_matches if m.group(1) == orig_label]
    if not orig_matches:
        reasons.append(f"original slot {orig_label} did not boot after drill")
        return False, None, reasons

    orig_pos = orig_matches[0].start()
    after_orig = log_tail[orig_pos:]

    if any(m.group(1) == drill_label for m in slot_matches if m.start() > orig_pos):
        reasons.append(f"drill slot {drill_label} booted again after {orig_label}")
        return False, orig_pos, reasons

    if _RECOVERY_SAFE_RE.search(after_orig):
        reasons.append(f"{orig_label} entered RECOVERY or SAFE MODE")
        return False, orig_pos, reasons

    diag_matches = list(_DIAG_RE.finditer(after_orig))
    if not diag_matches:
        reasons.append(f"missing diag Health/Gate line on {orig_label}")
        return False, orig_pos, reasons

    last_diag = diag_matches[-1]
    health, gate = last_diag.group(1), last_diag.group(2)
    if health != "HEALTHY" or gate != "PASS":
        reasons.append(f"{orig_label} unhealthy: Health={health} Gate={gate}")
        return False, orig_pos, reasons

    if not _NORMAL_BOOT_RE.search(after_orig):
        reasons.append(f"{orig_label} did not reach normal boot (no Wi-Fi start logged)")
        return False, orig_pos, reasons

    return True, orig_pos, reasons


def evaluate_rollback_log(
    log_text: str, orig_slot: int, expect: str
) -> tuple[bool, list[str]]:
    """Evaluate serial output from a rollback drill. Returns (passed, details)."""
    if orig_slot not in (0, 1):
        raise ValueError(f"Invalid orig_slot: {orig_slot}")
    if expect not in ("gate", "crash"):
        raise ValueError(f"Invalid expect mode: {expect}")

    details: list[str] = []
    drill_idx = log_text.find(DRILL_MARKER_STR)
    if drill_idx < 0:
        return False, [f"FAIL: drill marker '{DRILL_MARKER_STR}' not seen in serial log"]
    details.append(f"OK: drill marker '{DRILL_MARKER_STR}' observed")

    after_drill = log_text[drill_idx:]
    if expect == "gate":
        ev = _GATE_FAIL_RE.search(after_drill)
        if not ev:
            return False, details + [
                "FAIL: expected PENDING_VERIFY health gate rollback log not seen"
            ]
        details.append(f"OK: gate rollback trigger observed ({ev.group(0)})")
    else:
        ev = _CRASH_RE.search(after_drill)
        if not ev:
            return False, details + [
                "FAIL: expected crash/panic/WDT log marker not seen"
            ]
        details.append(f"OK: crash marker observed ({ev.group(0)})")

    after_ev = after_drill[ev.end() :]
    ok, _, slot_reasons = _check_orig_slot_healthy(after_ev, orig_slot)
    if not ok:
        return False, details + [f"FAIL: {r}" for r in slot_reasons]

    details.append(f"OK: rolled back to ota_{orig_slot} with Health=HEALTHY Gate=PASS")
    return True, details


def evaluate_interrupt_log(log_text: str, orig_slot: int) -> tuple[bool, list[str]]:
    """Evaluate serial output captured after resetting during an OTA download."""
    if orig_slot not in (0, 1):
        raise ValueError(f"Invalid orig_slot: {orig_slot}")

    details: list[str] = []
    txn = _TXN_ABORT_RE.search(log_text)
    if not txn:
        return False, ["FAIL: 'Recovered OTA txn: ... -> ABORTED' not seen in serial log"]
    details.append(f"OK: transaction recovered ({txn.group(0)})")

    ok, _, slot_reasons = _check_orig_slot_healthy(log_text, orig_slot)
    if not ok:
        return False, details + [f"FAIL: {r}" for r in slot_reasons]

    details.append(f"OK: ota_{orig_slot} booted with Health=HEALTHY Gate=PASS")
    return True, details


def evaluate_refuse_unsigned(
    slot_before: str,
    initial_status: dict,
    final_status: dict,
    max_dl_pct: int,
) -> tuple[bool, list[str]]:
    """Evaluate /api/status results for refuse-unsigned drill."""
    details: list[str] = []
    ok = True

    if initial_status.get("hasPubkey") is True:
        return False, ["FAIL: device already has a trusted public key"]
    details.append("OK: no trusted key present before update_now")

    gh_final = final_status.get("gh") or {}
    gh_msg = str(gh_final.get("status") or "")
    if "no trusted key" in gh_msg.lower():
        details.append(f"OK: gh.status reports '{gh_msg}'")
    else:
        ok = False
        details.append(f"FAIL: expected 'No trusted key' in gh.status, got '{gh_msg}'")

    slot_after = str(final_status.get("otaSlot") or "")
    if slot_after == slot_before and slot_before in ("ota_0", "ota_1"):
        details.append(f"OK: active slot unchanged ({slot_after})")
    else:
        ok = False
        details.append(f"FAIL: active slot changed ({slot_before!r} -> {slot_after!r})")

    if gh_final.get("downloading") is True:
        ok = False
        details.append("FAIL: gh.downloading is still true")
    elif max_dl_pct > 0:
        ok = False
        details.append(f"FAIL: download started (max dlPct={max_dl_pct}%)")
    else:
        details.append("OK: no download started (dlPct stayed 0%, downloading=false)")

    return ok, details


# ---------------------------------------------------------------------------
# Hardware & network helpers
# ---------------------------------------------------------------------------

def _esptool_prefix(esptool_path: str) -> list[str]:
    p = Path(esptool_path)
    if p.suffix.lower() == ".py":
        return [sys.executable, str(p)]
    return [str(p)]


def run_esptool(
    esptool_path: str,
    port: str,
    baud: int,
    sub_args: list[str],
    timeout_s: int = DEFAULT_ESPTOOL_TIMEOUT_S,
) -> None:
    """Invoke esptool.py v4.11 as a subprocess with timeout."""
    if not Path(esptool_path).is_file():
        raise FileNotFoundError(f"esptool path not found: {esptool_path}")
    cmd = [
        *_esptool_prefix(esptool_path),
        "--chip",
        "esp32",
        "--port",
        port,
        "--baud",
        str(baud),
        *sub_args,
    ]
    print(f"RUN: {' '.join(cmd)}")
    proc = subprocess.run(cmd, timeout=timeout_s, check=False)
    if proc.returncode != 0:
        raise RuntimeError(f"esptool failed with exit code {proc.returncode}")


def read_flash_bytes(
    esptool_path: str,
    port: str,
    baud: int,
    offset: int,
    length: int,
) -> bytes:
    """Read a flash region into a temporary file via esptool read_flash."""
    with tempfile.NamedTemporaryFile(prefix="rlp_read_", suffix=".bin", delete=False) as tf:
        tmp_path = Path(tf.name)
    try:
        run_esptool(
            esptool_path,
            port,
            baud,
            ["read_flash", f"0x{offset:X}", f"0x{length:X}", str(tmp_path)],
        )
        data = tmp_path.read_bytes()
        if len(data) != length:
            raise RuntimeError(f"Expected {length} bytes from flash, got {len(data)}")
        return data
    finally:
        tmp_path.unlink(missing_ok=True)


def write_flash_file(
    esptool_path: str,
    port: str,
    baud: int,
    offset: int,
    path: Path,
    *,
    allow_otadata: bool = False,
    after: str = "hard_reset",
) -> None:
    """Validate range, log offset/length, and flash a file via esptool write_flash."""
    size = path.stat().st_size
    validate_write_range(offset, size, allow_otadata=allow_otadata)
    print(
        f"FLASH PLAN: offset=0x{offset:06X} length={size} bytes (0x{size:X}) file={path}"
    )
    run_esptool(
        esptool_path,
        port,
        baud,
        ["--after", after, "write_flash", f"0x{offset:X}", str(path)],
    )


def open_serial_no_reset(port: str, baud: int):
    """Open serial port with DTR and RTS low before open so chip is not held in reset."""
    try:
        import serial  # type: ignore[import-untyped]
    except ImportError as exc:
        raise RuntimeError("pyserial is required for serial operations") from exc
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.2
    ser.dtr = False
    ser.rts = False
    ser.open()
    return ser


def pulse_rts_reset(ser) -> None:
    """Pulse RTS while keeping DTR low to trigger a normal EN hardware reset."""
    ser.dtr = False
    ser.rts = True
    time.sleep(0.12)
    ser.rts = False


def capture_serial(
    ser,
    timeout_s: float,
    *,
    stop_fn=None,
    pin: str | None = None,
    log_out: Path | None = None,
) -> str:
    """Capture UART0 serial output with timeout and PIN redaction."""
    deadline = time.monotonic() + timeout_s
    chunks: list[str] = []
    line_buf = ""

    def emit(raw_line: str) -> None:
        safe = redact_pin(raw_line, pin)
        print(f"  [UART] {safe}", flush=True)
        chunks.append(safe + "\n")

    while time.monotonic() < deadline:
        raw = ser.read(ser.in_waiting or 1)
        if raw:
            text = raw.decode("utf-8", "replace")
            line_buf += text
            while "\n" in line_buf:
                line, line_buf = line_buf.split("\n", 1)
                emit(line.rstrip("\r"))
            if stop_fn is not None and stop_fn("".join(chunks) + line_buf):
                break
        else:
            if stop_fn is not None and stop_fn("".join(chunks) + line_buf):
                break

    if line_buf:
        emit(line_buf.rstrip("\r"))

    full_log = "".join(chunks)
    if log_out is not None:
        log_out.write_text(redact_pin(full_log, pin), encoding="utf-8")
        print(f"Saved redacted serial log to {log_out}")
    return full_log


def read_pin() -> str:
    """Read WebAdminPIN from RLP_PIN env var or getpass prompt. Never from argv."""
    env_pin = os.environ.get("RLP_PIN", "").strip()
    if env_pin:
        pin = env_pin
    else:
        pin = getpass.getpass("6-digit WebAdminPIN (from LCD): ").strip()
    if not (len(pin) == 6 and pin.isdigit()):
        raise ValueError("WebAdminPIN must be exactly 6 digits")
    return pin


def _make_tls_context() -> ssl.SSLContext:
    """Create a TLS context that accepts the device's self-signed certificate."""
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    return ctx


class _PinnedHTTPSConnection(http.client.HTTPSConnection):
    """HTTPSConnection that verifies peer cert SHA-256 before sending any request data."""

    def __init__(self, host: str, port: int = 443, timeout: float = DEFAULT_HTTP_TIMEOUT_S,
                 context: ssl.SSLContext | None = None, expected_fp: str | None = None) -> None:
        super().__init__(host, port=port, timeout=timeout, context=context)
        self._expected_fp = expected_fp

    def connect(self) -> None:
        super().connect()
        if self._expected_fp:
            der = self.sock.getpeercert(binary_form=True) if self.sock else None
            if not der:
                self.close()
                raise RuntimeError("Server did not present a TLS certificate")
            ok, actual = cert_fp_matches(der, self._expected_fp)
            if not ok:
                self.close()
                raise RuntimeError(
                    f"TLS certificate fingerprint mismatch: expected {self._expected_fp.upper()}, "
                    f"got {actual.upper()} (refusing to send PIN)"
                )


def warn_if_no_cert_fp(cert_fp: str | None) -> str | None:
    """Validate optional --cert-fp or print a loud warning when omitted."""
    if cert_fp:
        want = normalize_cert_fp(cert_fp)
        print(f"Pinning TLS certificate SHA-256 prefix: {want.upper()}")
        return want
    print(
        "WARNING: --cert-fp not provided; accepting self-signed TLS certificate without "
        "verifying device identity. Compare with LCD CONNECT screen before trusting."
    )
    return None


def http_json(
    base: str,
    path: str,
    method: str = "GET",
    body: dict | None = None,
    headers: dict[str, str] | None = None,
    timeout_s: float = DEFAULT_HTTP_TIMEOUT_S,
    cert_fp: str | None = None,
) -> tuple[int, dict]:
    """Send an HTTPS JSON request with optional peer certificate fingerprint pinning."""
    parsed_url = urllib.parse.urlparse(base)
    host = parsed_url.hostname or base
    port = parsed_url.port or (443 if parsed_url.scheme == "https" else 80)
    hdrs = dict(headers or {})
    data = None
    if body is not None:
        data = json.dumps(body).encode("utf-8")
        hdrs.setdefault("Content-Type", "application/json")
    if parsed_url.scheme == "https":
        conn: http.client.HTTPConnection = _PinnedHTTPSConnection(
            host, port=port, timeout=timeout_s, context=_make_tls_context(), expected_fp=cert_fp
        )
    else:
        conn = http.client.HTTPConnection(host, port=port, timeout=timeout_s)
    try:
        conn.request(method, path, body=data, headers=hdrs)
        resp = conn.getresponse()
        raw = resp.read().decode("utf-8", "replace")
        code = resp.status
        try:
            parsed = json.loads(raw) if raw else {}
        except json.JSONDecodeError:
            parsed = {"raw": raw}
        return code, parsed
    finally:
        conn.close()


def web_login(base: str, pin: str, cert_fp: str | None = None) -> tuple[str, str]:
    """Authenticate to /api/auth and return (token, csrf)."""
    code, resp = http_json(base, "/api/auth", "POST", {"pin": pin}, cert_fp=cert_fp)
    if code != 200 or not resp.get("ok"):
        raise RuntimeError(f"Login failed (HTTP {code}): {redact_pin(str(resp), pin)}")
    return str(resp["token"]), str(resp["csrf"])


def web_status(base: str, token: str, cert_fp: str | None = None) -> dict:
    """Fetch authenticated /api/status."""
    code, resp = http_json(base, "/api/status", "GET", headers={"X-RLP-Token": token}, cert_fp=cert_fp)
    if code != 200 or resp.get("locked") is True:
        raise RuntimeError(f"GET /api/status failed or locked (HTTP {code})")
    return resp


def web_logout(base: str, token: str, csrf: str, cert_fp: str | None = None) -> None:
    """Best-effort logout to clear session slot."""
    try:
        http_json(
            base,
            "/api/logout",
            "POST",
            {},
            headers={"X-RLP-Token": token, "X-RLP-CSRF": csrf},
            timeout_s=3.0,
            cert_fp=cert_fp,
        )
    except Exception:
        pass


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def verify_backup_file(path: Path) -> None:
    if not path.is_file():
        raise FileNotFoundError(f"Backup file not found: {path}")
    size = path.stat().st_size
    if size != FLASH_SIZE:
        raise ValueError(f"Backup size must be {FLASH_SIZE} bytes (4 MB), got {size}")


def print_otadata_summary(info: OtaDataInfo) -> None:
    for e in info.entries:
        print(
            f"  otadata sector {e.sector} (0x{e.offset:06X}): "
            f"seq={e.ota_seq} (0x{e.ota_seq:08X}) state={e.state_name} "
            f"crc_valid={e.crc_valid} bootable={e.bootable} slot={e.slot}"
        )
    print(
        f"  active_slot=ota_{info.active_slot} has_valid_entry={info.has_valid_entry} "
        f"write_sector={info.target_sector} (0x{info.target_sector_offset:06X})"
    )


# ---------------------------------------------------------------------------
# Subcommand handlers
# ---------------------------------------------------------------------------

def cmd_backup(args: argparse.Namespace) -> int:
    out_path = Path(args.out)
    if out_path.exists():
        print(f"FAIL: refusing to overwrite existing file: {out_path}")
        return 1

    print(f"FLASH READ PLAN: offset=0x000000 length={FLASH_SIZE} bytes (0x{FLASH_SIZE:X}) -> {out_path}")
    cmd = [
        *_esptool_prefix(args.esptool),
        "--chip",
        "esp32",
        "--port",
        args.port,
        "--baud",
        str(args.baud),
        "read_flash",
        "0x0",
        f"0x{FLASH_SIZE:X}",
        str(out_path),
    ]
    if args.dry_run:
        print(f"DRY RUN: {' '.join(cmd)}")
        print("DRY RUN PASS (no hardware accessed)")
        return 0

    run_esptool(
        args.esptool,
        args.port,
        args.baud,
        ["read_flash", "0x0", f"0x{FLASH_SIZE:X}", str(out_path)],
    )
    if not out_path.is_file():
        print(f"FAIL: backup file missing after read_flash: {out_path}")
        return 1
    size = out_path.stat().st_size
    if size != FLASH_SIZE:
        print(f"FAIL: backup size mismatch: got {size} bytes, expected {FLASH_SIZE}")
        return 1
    digest = sha256_file(out_path)
    print(f"Backup size: {size} bytes")
    print(f"SHA-256: {digest}")
    print("PASS: 4 MB flash backup complete")
    return 0


def cmd_rollback(args: argparse.Namespace) -> int:
    if not args.yes_overwrite_inactive_slot:
        print("FAIL: rollback requires --yes-overwrite-inactive-slot")
        return 1

    backup_path = Path(args.backup)
    verify_backup_file(backup_path)
    image_path = Path(args.image)
    if not image_path.is_file():
        print(f"FAIL: drill image not found: {image_path}")
        return 1
    drill_bytes = image_path.read_bytes()
    validate_drill_image(drill_bytes)

    if args.dry_run:
        print("DRY RUN: reading otadata from backup file for preview (no hardware accessed)")
        with backup_path.open("rb") as f:
            f.seek(OTADATA_OFFSET)
            otadata_bytes = f.read(OTADATA_SIZE)
    else:
        print(f"Reading otadata (offset=0x{OTADATA_OFFSET:06X} length=0x{OTADATA_SIZE:X}) from device...")
        otadata_bytes = read_flash_bytes(
            args.esptool, args.port, args.baud, OTADATA_OFFSET, OTADATA_SIZE
        )

    plan = plan_rollback(otadata_bytes, drill_bytes)
    print("otadata analysis:")
    print_otadata_summary(plan.otadata)
    if not plan.otadata.has_valid_entry:
        print(
            "WARNING: otadata has no valid active entry; rollback relies on ESP-IDF defaulting to ota_0."
        )
    print(
        f"FLASH WRITE 1: offset=0x{plan.slot_offset:06X} length={plan.image_size} bytes "
        f"(0x{plan.image_size:X}) -> {plan.slot_name} ({image_path})"
    )
    print(
        f"FLASH WRITE 2: offset=0x{plan.otadata_sector_offset:06X} length={OTADATA_SECTOR_SIZE} bytes "
        f"(0x{OTADATA_SECTOR_SIZE:X}) -> otadata sector {plan.otadata.target_sector} "
        f"(seq={plan.new_seq}, state=ESP_OTA_IMG_NEW)"
    )

    if args.dry_run:
        prefix = " ".join(_esptool_prefix(args.esptool))
        print(
            f"DRY RUN: {prefix} --chip esp32 --port {args.port} --baud {args.baud} "
            f"--after no_reset write_flash 0x{plan.slot_offset:X} {image_path}"
        )
        print(
            f"DRY RUN: {prefix} --chip esp32 --port {args.port} --baud {args.baud} "
            f"--after no_reset write_flash 0x{plan.otadata_sector_offset:X} <otadata_sector.bin>"
        )
        print("DRY RUN: open serial with DTR=low, RTS=low; pulse RTS; capture boot log")
        print("DRY RUN PASS (no hardware modified)")
        return 0

    with tempfile.NamedTemporaryFile(prefix="rlp_otadata_", suffix=".bin", delete=False) as tf:
        tf.write(plan.otadata_sector_bytes)
        otadata_tmp = Path(tf.name)
    try:
        write_flash_file(
            args.esptool,
            args.port,
            args.baud,
            plan.slot_offset,
            image_path,
            allow_otadata=False,
            after="no_reset",
        )
        write_flash_file(
            args.esptool,
            args.port,
            args.baud,
            plan.otadata_sector_offset,
            otadata_tmp,
            allow_otadata=True,
            after="no_reset",
        )
    finally:
        otadata_tmp.unlink(missing_ok=True)

    print(CALIBRATION_NOTICE)
    print(f"Opening {args.port} at {args.serial_baud} baud (DTR=low, RTS=low) and resetting...")
    log_out = Path(args.log_out) if args.log_out else None
    ser = open_serial_no_reset(args.port, args.serial_baud)
    try:
        time.sleep(0.05)
        pulse_rts_reset(ser)

        def done(buf: str) -> bool:
            ok, _ = evaluate_rollback_log(buf, plan.otadata.active_slot, args.expect)
            return ok

        log_text = capture_serial(
            ser, args.timeout, stop_fn=done, log_out=log_out
        )
    finally:
        ser.close()

    passed, details = evaluate_rollback_log(log_text, plan.otadata.active_slot, args.expect)
    for line in details:
        print(line)
    print("PASS: rollback drill succeeded" if passed else "FAIL: rollback drill did not pass")
    return 0 if passed else 1


def cmd_restore_slot(args: argparse.Namespace) -> int:
    backup_path = Path(args.backup)
    verify_backup_file(backup_path)
    target_slot = args.slot
    slot_offset, slot_size, slot_name = SLOT_LAYOUT[target_slot]

    if args.dry_run:
        print("DRY RUN: reading otadata from backup file for preview (no hardware accessed)")
        with backup_path.open("rb") as f:
            f.seek(OTADATA_OFFSET)
            otadata_bytes = f.read(OTADATA_SIZE)
    else:
        print(f"Reading otadata (offset=0x{OTADATA_OFFSET:06X} length=0x{OTADATA_SIZE:X}) from device...")
        otadata_bytes = read_flash_bytes(
            args.esptool, args.port, args.baud, OTADATA_OFFSET, OTADATA_SIZE
        )

    info = parse_otadata(otadata_bytes)
    print("otadata analysis:")
    print_otadata_summary(info)
    if target_slot == info.active_slot:
        print(f"FAIL: refusing to overwrite active slot {slot_name}")
        return 1

    validate_write_range(slot_offset, slot_size, allow_otadata=False)
    print(
        f"FLASH WRITE PLAN: offset=0x{slot_offset:06X} length={slot_size} bytes "
        f"(0x{slot_size:X}) -> {slot_name} (from {backup_path})"
    )
    if args.dry_run:
        prefix = " ".join(_esptool_prefix(args.esptool))
        print(
            f"DRY RUN: {prefix} --chip esp32 --port {args.port} --baud {args.baud} "
            f"--after hard_reset write_flash 0x{slot_offset:X} <{slot_name}_slice.bin>"
        )
        print("DRY RUN PASS (no hardware modified)")
        return 0

    with backup_path.open("rb") as f:
        f.seek(slot_offset)
        slot_bytes = f.read(slot_size)
    if len(slot_bytes) != slot_size:
        print(f"FAIL: backup slice too short: {len(slot_bytes)} != {slot_size}")
        return 1

    with tempfile.NamedTemporaryFile(prefix=f"rlp_{slot_name}_", suffix=".bin", delete=False) as tf:
        tf.write(slot_bytes)
        slot_tmp = Path(tf.name)
    try:
        write_flash_file(
            args.esptool,
            args.port,
            args.baud,
            slot_offset,
            slot_tmp,
            allow_otadata=False,
            after="hard_reset",
        )
    finally:
        slot_tmp.unlink(missing_ok=True)

    print(f"PASS: restored {slot_name} from {backup_path}")
    return 0


def cmd_interrupt(args: argparse.Namespace) -> int:
    if not (1 <= args.percent <= 90):
        print("FAIL: --percent must be between 1 and 90")
        return 1
    base = f"https://{args.ip}"
    print(CALIBRATION_NOTICE)
    if args.dry_run:
        print(f"DRY RUN: POST {base}/api/auth (PIN from RLP_PIN or getpass)")
        print(f"DRY RUN: GET {base}/api/status (require gh.updAvail=true)")
        print(f"DRY RUN: open {args.port} at {args.serial_baud} baud (DTR=low, RTS=low)")
        print(f"DRY RUN: POST {base}/api/gh/action {{'action': 'update_now'}}")
        print(f"DRY RUN: read 'Download N%' lines from {args.port} until N >= {args.percent}, then RTS reset")
        print("DRY RUN: capture serial and verify ABORTED recovery, original slot, healthy boot")
        print("DRY RUN PASS (no hardware accessed)")
        return 0

    cert_fp = warn_if_no_cert_fp(args.cert_fp)
    pin = read_pin()
    tok, csrf = web_login(base, pin, cert_fp=cert_fp)
    ser = None
    try:
        st0 = web_status(base, tok, cert_fp=cert_fp)
        gh0 = st0.get("gh") or {}
        if not gh0.get("updAvail"):
            print("FAIL: no pending update available (gh.updAvail is false)")
            return 1
        slot_before = str(st0.get("otaSlot") or "")
        if slot_before not in ("ota_0", "ota_1"):
            print(f"FAIL: unexpected active slot: {slot_before!r}")
            return 1
        orig_slot = 0 if slot_before == "ota_0" else 1
        print(
            f"Pending update: {gh0.get('availTag')} | active slot: {slot_before} | "
            f"interrupt target: {args.percent}%"
        )

        ser = open_serial_no_reset(args.port, args.serial_baud)
        code, act = http_json(
            base,
            "/api/gh/action",
            "POST",
            {"action": "update_now"},
            headers={"X-RLP-Token": tok, "X-RLP-CSRF": csrf},
            cert_fp=cert_fp,
        )
        if code != 200 or not act.get("ok"):
            print(f"FAIL: update_now rejected (HTTP {code}): {redact_pin(str(act), pin)}")
            return 1
        print("Started update_now; the Web UI pauses, so reading progress from serial...")

        dl_deadline = time.monotonic() + args.timeout
        reached = False
        while time.monotonic() < dl_deadline:
            line = ser.readline().decode("utf-8", "replace").strip()
            if not line:
                continue
            print(f"  [UART] {redact_pin(line, pin)}", flush=True)
            progress = download_progress(line)
            if progress is not None and progress >= args.percent:
                reached = True
                break
            if "OTA txn" in line and ("ABORTED" in line or "FAILED" in line):
                print(f"FAIL: download stopped before {args.percent}%")
                return 1

        if not reached:
            print(f"FAIL: timed out waiting for download progress >= {args.percent}%")
            return 1

        print(f"Target {args.percent}% reached — pulsing RTS to reset board!")
        pulse_rts_reset(ser)

        log_out = Path(args.log_out) if args.log_out else None

        def done(buf: str) -> bool:
            ok, _ = evaluate_interrupt_log(buf, orig_slot)
            return ok

        log_text = capture_serial(
            ser, args.boot_timeout, stop_fn=done, pin=pin, log_out=log_out
        )
    finally:
        web_logout(base, tok, csrf, cert_fp=cert_fp)
        if ser is not None:
            ser.close()

    passed, details = evaluate_interrupt_log(log_text, orig_slot)
    for line in details:
        print(line)
    print("PASS: interrupt drill succeeded" if passed else "FAIL: interrupt drill did not pass")
    return 0 if passed else 1


def cmd_refuse_unsigned(args: argparse.Namespace) -> int:
    base = f"https://{args.ip}"
    print(CALIBRATION_NOTICE)
    if args.dry_run:
        print(f"DRY RUN: POST {base}/api/auth (PIN from RLP_PIN or getpass)")
        print(f"DRY RUN: GET {base}/api/status (require hasPubkey=false, gh.updAvail=true)")
        print(f"DRY RUN: POST {base}/api/gh/action {{'action': 'update_now'}}")
        print(f"DRY RUN: poll {base}/api/status for 'No trusted key', unchanged slot, no download")
        print("DRY RUN PASS (no hardware accessed)")
        return 0

    cert_fp = warn_if_no_cert_fp(args.cert_fp)
    pin = read_pin()
    tok, csrf = web_login(base, pin, cert_fp=cert_fp)
    try:
        st0 = web_status(base, tok, cert_fp=cert_fp)
        if st0.get("hasPubkey") is True:
            print("FAIL: device has a trusted public key; refuse-unsigned requires no trusted key")
            return 1
        gh0 = st0.get("gh") or {}
        if not gh0.get("updAvail"):
            print("FAIL: no pending update available (gh.updAvail is false)")
            return 1
        slot_before = str(st0.get("otaSlot") or "")
        print(f"Active slot before: {slot_before} | hasPubkey=False | pending={gh0.get('availTag')}")

        code, act = http_json(
            base,
            "/api/gh/action",
            "POST",
            {"action": "update_now"},
            headers={"X-RLP-Token": tok, "X-RLP-CSRF": csrf},
            cert_fp=cert_fp,
        )
        if code != 200 or not act.get("ok"):
            print(f"FAIL: update_now rejected unexpectedly (HTTP {code}): {redact_pin(str(act), pin)}")
            return 1

        deadline = time.monotonic() + args.timeout
        max_dl_pct = 0
        st_final = st0
        while time.monotonic() < deadline:
            time.sleep(0.25)
            st_final = web_status(base, tok, cert_fp=cert_fp)
            gh = st_final.get("gh") or {}
            pct = int(gh.get("dlPct") or 0)
            if pct > max_dl_pct:
                max_dl_pct = pct
            msg = str(gh.get("status") or "")
            downloading = bool(gh.get("downloading"))
            if not downloading and msg != "Downloading...":
                break
    finally:
        web_logout(base, tok, csrf, cert_fp=cert_fp)

    passed, details = evaluate_refuse_unsigned(slot_before, st0, st_final, max_dl_pct)
    for line in details:
        print(redact_pin(line, pin))
    print(
        "PASS: refuse-unsigned drill succeeded"
        if passed
        else "FAIL: refuse-unsigned drill did not pass"
    )
    return 0 if passed else 1


# ---------------------------------------------------------------------------
# Offline self-test
# ---------------------------------------------------------------------------

def _assert_raises(exc_type: type[BaseException], fn, *args, **kwargs) -> None:
    try:
        fn(*args, **kwargs)
    except exc_type:
        return
    raise AssertionError(f"Expected {exc_type.__name__} from {fn.__name__}")


def run_self_test() -> int:
    """Verify otadata parse/build, write guards, redaction, and log evaluation offline."""
    # 1. CRC32 matches ESP-IDF 5.5 spec (zlib.crc32(seq_bytes, 0xFFFFFFFF))
    assert ota_select_crc(1) == 0x4743989A  # known value written by ESP-IDF for ota_seq=1
    for seq in (1, 2, 3, 42, 0x12345678):
        expected = zlib.crc32(struct.pack("<I", seq), 0xFFFFFFFF) & 0xFFFFFFFF
        assert ota_select_crc(seq) == expected, f"CRC mismatch for seq={seq}"

    # 2. Entry packing format (32 bytes, 20x 0xFF label, state, crc)
    ent = build_otadata_entry(2, ESP_OTA_IMG_NEW)
    assert len(ent) == 32
    s_seq, s_lbl, s_state, s_crc = struct.unpack("<I20sII", ent)
    assert s_seq == 2
    assert s_lbl == b"\xff" * 20
    assert s_state == ESP_OTA_IMG_NEW
    assert s_crc == ota_select_crc(2)
    _assert_raises(ValueError, build_otadata_entry, 0)
    _assert_raises(ValueError, build_otadata_entry, 0xFFFFFFFF)

    # 3. otadata parsing: fresh erased partition
    blank = b"\xff" * OTADATA_SIZE
    info_blank = parse_otadata(blank)
    assert not info_blank.has_valid_entry
    assert info_blank.active_slot == 0
    assert info_blank.target_sector == 0
    assert choose_next_seq(info_blank.max_crc_valid_seq, 1) == 2

    # 4. Single valid entry in sector 0 (seq=1 -> ota_0)
    s0 = build_otadata_sector(1, ESP_OTA_IMG_VALID) + b"\xff" * OTADATA_SECTOR_SIZE
    info_s0 = parse_otadata(s0)
    assert info_s0.has_valid_entry and info_s0.active_slot == 0
    assert info_s0.target_sector == 1
    assert info_s0.target_sector_offset == 0x00F000

    # 5. Single valid entry in sector 1 (seq=2 -> ota_1)
    s1 = b"\xff" * OTADATA_SECTOR_SIZE + build_otadata_sector(2, ESP_OTA_IMG_VALID)
    info_s1 = parse_otadata(s1)
    assert info_s1.has_valid_entry and info_s1.active_slot == 1
    assert info_s1.target_sector == 0
    assert info_s1.target_sector_offset == 0x00E000

    # 6. Both sectors valid -> higher seq wins, writes to OLD sector
    both = build_otadata_sector(3, ESP_OTA_IMG_VALID) + build_otadata_sector(2, ESP_OTA_IMG_VALID)
    info_both = parse_otadata(both)
    assert info_both.active_slot == 0 and info_both.active_entry.ota_seq == 3
    assert info_both.target_sector == 1  # preserves sector 0 (seq=3)

    # 7. Corrupt CRC in higher-seq sector falls back to valid lower-seq sector
    bad_s1 = bytearray(build_otadata_sector(4, ESP_OTA_IMG_VALID))
    bad_s1[31] ^= 0x01
    corrupt = build_otadata_sector(1, ESP_OTA_IMG_VALID) + bytes(bad_s1)
    info_corrupt = parse_otadata(corrupt)
    assert info_corrupt.active_slot == 0 and info_corrupt.active_entry.ota_seq == 1
    assert info_corrupt.target_sector == 1

    # 8. ABORTED/INVALID higher entry ignored for active slot, new seq strictly higher
    aborted = build_otadata_sector(1, ESP_OTA_IMG_VALID) + build_otadata_sector(
        2, ESP_OTA_IMG_ABORTED
    )
    info_ab = parse_otadata(aborted)
    assert info_ab.active_slot == 0
    assert info_ab.target_sector == 1
    assert choose_next_seq(info_ab.max_crc_valid_seq, 1) == 4

    _assert_raises(ValueError, parse_otadata, b"\xff" * 64)

    # 9. plan_rollback verification
    drill_img = b"\xe9" + b"x" * 100 + DRILL_MARKER + b"y" * 100
    plan = plan_rollback(s0, drill_img)
    assert plan.inactive_slot == 1 and plan.slot_offset == 0x170000
    assert plan.otadata_sector_offset == 0x00F000
    assert plan.new_seq == 2
    assert len(plan.otadata_entry_bytes) == 32
    assert len(plan.otadata_sector_bytes) == 0x1000
    _assert_raises(ValueError, validate_drill_image, b"\xe9" + b"no marker")
    _assert_raises(ValueError, validate_drill_image, b"")
    _assert_raises(ValueError, validate_drill_image, DRILL_MARKER + b"x" * 0x160000)

    # 10. Write range guards
    validate_write_range(0x010000, 0x150000)
    validate_write_range(0x170000, 0x290000)
    validate_write_range(0x00E000, 0x1000, allow_otadata=True)
    validate_write_range(0x00F000, 0x1000, allow_otadata=True)
    _assert_raises(ValueError, validate_write_range, 0x001000, 0x1000)  # bootloader
    _assert_raises(ValueError, validate_write_range, 0x008000, 0x1000)  # partition table
    _assert_raises(ValueError, validate_write_range, 0x009000, 0x4000)  # nvs
    _assert_raises(ValueError, validate_write_range, 0x00D000, 0x1000)  # phy_init
    _assert_raises(ValueError, validate_write_range, 0x00E000, 0x1000, allow_otadata=False)
    _assert_raises(ValueError, validate_write_range, 0x00E000, 0x2000, allow_otadata=True)
    _assert_raises(ValueError, validate_write_range, 0x160000, 0x1000)  # seerfs
    _assert_raises(ValueError, validate_write_range, 0x150000, 0x20000)  # seerfs, unaligned start
    _assert_raises(ValueError, validate_write_range, 0x15FFFF, 0x0010)  # spans ota_0/seerfs
    _assert_raises(ValueError, validate_write_range, 0x010000, 0)

    # 11. PIN redaction
    assert redact_pin("[RLP24] WebAdminPIN=482910 (LCD)") == "[RLP24] WebAdminPIN=[REDACTED] (LCD)"
    assert redact_pin("[RLP24] WebAdminPIN=[CUSTOM] (LCD)") == "[RLP24] WebAdminPIN=[CUSTOM] (LCD)"
    assert redact_pin("PIN was 482910!", "482910") == "PIN was [REDACTED]!"

    # 12. Rollback log evaluation
    gate_pass = (
        "I (100) boot: === RLP_DRILL_BUILD gate ===\n"
        "W (120) upd: Image is PENDING_VERIFY — awaiting health confirmation\n"
        "E (150) boot: PENDING_VERIFY health gate FAILED (App image invalid) — rolling back!\n"
        "W (155) upd: Triggering ESP-IDF automatic rollback!\n"
        "I (90) upd: v2.4.0 b1 sha=abcd slot=ota_0(52%) alt=ota_1(2.4.0) part=OK compat=OK\n"
        "I (140) diag: Health=HEALTHY Gate=PASS Heap=140K Min=120K OTA=52% LCD=1 Touch=1\n"
        "I (2292) net: Wi-Fi STA initialized (offline until joined)\n"
    )
    ok, _ = evaluate_rollback_log(gate_pass, 0, "gate")
    assert ok
    ok, _ = evaluate_rollback_log(gate_pass, 0, "crash")
    assert not ok

    crash_pass = (
        "I (100) boot: RLP_DRILL_BUILD crash\n"
        "Guru Meditation Error: Core  0 panic'ed (LoadProhibited).\n"
        "I (90) upd: v2.4.0 b1 sha=abcd slot=ota_0(52%) alt=ota_1(2.4.0) part=OK compat=OK\n"
        "I (140) diag: Health=HEALTHY Gate=PASS Heap=140K Min=120K OTA=52% LCD=1 Touch=1\n"
        "I (2292) net: Wi-Fi STA initialized (offline until joined)\n"
    )
    ok, _ = evaluate_rollback_log(crash_pass, 0, "crash")
    assert ok
    ok, _ = evaluate_rollback_log(crash_pass, 0, "gate")
    assert not ok

    # Fail: healthy original slot, but log ends before normal boot is proven
    ok, _ = evaluate_rollback_log(gate_pass.split("I (2292)")[0], 0, "gate")
    assert not ok

    # Fail: stayed on drill slot
    stayed = (
        "I (100) boot: RLP_DRILL_BUILD gate\n"
        "E (150) boot: PENDING_VERIFY health gate FAILED (x) — rolling back!\n"
        "I (90) upd: v2.4.0 b1 sha=abcd slot=ota_1(52%) alt=ota_0(2.4.0) part=OK compat=OK\n"
        "I (140) diag: Health=HEALTHY Gate=PASS Heap=140K Min=120K OTA=52% LCD=1 Touch=1\n"
    )
    ok, _ = evaluate_rollback_log(stayed, 0, "gate")
    assert not ok

    # Fail: recovery mode on original slot
    rec = (
        "I (100) boot: RLP_DRILL_BUILD gate\n"
        "E (150) boot: PENDING_VERIFY health gate FAILED (x) — rolling back!\n"
        "I (90) upd: v2.4.0 b1 sha=abcd slot=ota_0(52%) alt=ota_1(2.4.0) part=OK compat=OK\n"
        "I (140) diag: Health=HEALTHY Gate=PASS Heap=140K Min=120K OTA=52% LCD=1 Touch=1\n"
        "W (160) boot: RECOVERY MODE: Repeated crash/WDT resets (>=3)\n"
    )
    ok, _ = evaluate_rollback_log(rec, 0, "gate")
    assert not ok

    # Fail: reversed ordering (healthy before drill boot)
    rev = (
        "I (90) upd: v2.4.0 b1 sha=abcd slot=ota_0(52%) alt=ota_1(2.4.0) part=OK compat=OK\n"
        "I (140) diag: Health=HEALTHY Gate=PASS Heap=140K Min=120K OTA=52% LCD=1 Touch=1\n"
        "I (100) boot: RLP_DRILL_BUILD gate\n"
        "E (150) boot: PENDING_VERIFY health gate FAILED (x) — rolling back!\n"
    )
    ok, _ = evaluate_rollback_log(rev, 0, "gate")
    assert not ok

    # 13. Interrupt log evaluation
    int_pass = (
        "W (110) txn: Recovered OTA txn: DOWNLOADING -> ABORTED (Interrupted by reset/power loss)\n"
        "I (120) upd: v2.4.0 b1 sha=abcd slot=ota_1(50%) alt=ota_0(2.4.0) part=OK compat=OK\n"
        "I (160) diag: Health=HEALTHY Gate=PASS Heap=140K Min=120K OTA=50% LCD=1 Touch=1\n"
        "I (2292) net: Wi-Fi STA initialized (offline until joined)\n"
    )
    ok, _ = evaluate_interrupt_log(int_pass, 1)
    assert ok
    ok, _ = evaluate_interrupt_log(int_pass, 0)
    assert not ok
    ok, _ = evaluate_interrupt_log("I (120) upd: v2.4.0 slot=ota_1(50%)\n", 1)
    assert not ok

    # 14. Refuse-unsigned evaluation
    st_init = {"hasPubkey": False, "otaSlot": "ota_0", "gh": {"updAvail": True, "dlPct": 0}}
    st_ok = {
        "hasPubkey": False,
        "otaSlot": "ota_0",
        "gh": {"status": "No trusted key", "downloading": False, "dlPct": 0},
    }
    ok, _ = evaluate_refuse_unsigned("ota_0", st_init, st_ok, 0)
    assert ok
    ok, _ = evaluate_refuse_unsigned("ota_0", st_init, st_ok, 5)
    assert not ok
    st_moved = dict(st_ok, otaSlot="ota_1")
    ok, _ = evaluate_refuse_unsigned("ota_0", st_init, st_moved, 0)
    assert not ok
    ok, _ = evaluate_refuse_unsigned("ota_0", {"hasPubkey": True}, st_ok, 0)
    assert not ok

    assert download_progress("I (60262) gh: Download 30%") == 30
    assert download_progress("I (60262) gh: Heap before download: free=1") is None

    # 15. Certificate fingerprint normalization and matching (reject < 8 bytes)
    fake_der = b"rl-phantom-test-certificate-der-payload"
    full_hex = hashlib.sha256(fake_der).hexdigest()
    colon_full = ":".join(full_hex[i : i + 2].upper() for i in range(0, len(full_hex), 2))
    colon_short = ":".join(full_hex[i : i + 2].upper() for i in range(0, 16, 2))
    assert cert_fp_matches(fake_der, full_hex)[0]
    assert cert_fp_matches(fake_der, colon_full)[0]
    assert cert_fp_matches(fake_der, full_hex[:16])[0]
    assert cert_fp_matches(fake_der, colon_short)[0]
    assert not cert_fp_matches(fake_der, "00" * 8)[0]
    assert not cert_fp_matches(fake_der, "00" * 32)[0]
    _assert_raises(ValueError, normalize_cert_fp, full_hex[:14])  # 7 bytes < 8
    _assert_raises(ValueError, normalize_cert_fp, "AB:CD:EF:01:23:45:67")  # 7 bytes
    _assert_raises(ValueError, normalize_cert_fp, "")
    _assert_raises(ValueError, normalize_cert_fp, full_hex[:17])  # odd length
    _assert_raises(ValueError, normalize_cert_fp, "GG" * 8)  # non-hex
    _assert_raises(ValueError, normalize_cert_fp, "AA" * 33)  # > 32 bytes

    print("PASS: all ota_drill.py self-tests passed")
    return 0


# ---------------------------------------------------------------------------
# CLI parser
# ---------------------------------------------------------------------------

def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        description="OverSeer hardware reliability drills (4 MB dual-OTA ESP32)"
    )
    ap.add_argument(
        "--self-test",
        action="store_true",
        help="Run offline pure-function tests without hardware",
    )
    sub = ap.add_subparsers(dest="cmd")

    def add_flash_args(p: argparse.ArgumentParser) -> None:
        p.add_argument("--esptool", required=True, help="Path to esptool.py (v4.11) or executable")
        p.add_argument("--port", required=True, help="Serial port (e.g. COM5 or /dev/ttyUSB0)")
        p.add_argument("--baud", type=int, default=DEFAULT_ESPTOOL_BAUD, help="esptool flash baud")
        p.add_argument("--dry-run", action="store_true", help="Print plan without touching hardware")

    p_bak = sub.add_parser("backup", help="Back up full 4 MB flash and print SHA-256")
    add_flash_args(p_bak)
    p_bak.add_argument("--out", required=True, help="Output backup file path (must not exist)")
    p_bak.set_defaults(func=cmd_backup)

    p_rb = sub.add_parser("rollback", help="Write drill image to inactive slot and verify rollback")
    add_flash_args(p_rb)
    p_rb.add_argument("--image", required=True, help="DRILL_BIN containing b'RLP_DRILL_BUILD'")
    p_rb.add_argument("--expect", required=True, choices=("gate", "crash"), help="Expected failure mode")
    p_rb.add_argument("--backup", required=True, help="Existing 4 MB full-flash backup file")
    p_rb.add_argument(
        "--yes-overwrite-inactive-slot",
        action="store_true",
        help="Required safety confirmation to overwrite inactive OTA slot and one otadata sector",
    )
    p_rb.add_argument("--serial-baud", type=int, default=DEFAULT_SERIAL_BAUD, help="UART0 baud")
    p_rb.add_argument("--timeout", type=float, default=60.0, help="Boot capture timeout (seconds)")
    p_rb.add_argument("--log-out", help="Optional path to save redacted serial log")
    p_rb.set_defaults(func=cmd_rollback)

    p_rs = sub.add_parser("restore-slot", help="Restore inactive OTA slot from 4 MB backup")
    add_flash_args(p_rs)
    p_rs.add_argument("--backup", required=True, help="Existing 4 MB full-flash backup file")
    p_rs.add_argument("--slot", required=True, type=int, choices=(0, 1), help="Slot index to restore")
    p_rs.set_defaults(func=cmd_restore_slot)

    p_int = sub.add_parser("interrupt", help="Reset during OTA download and verify ABORTED recovery")
    p_int.add_argument("--ip", required=True, help="Device IPv4 address")
    p_int.add_argument("--cert-fp", help="Expected TLS cert SHA-256 or >=8-byte LCD prefix (colons optional)")
    p_int.add_argument("--percent", required=True, type=int, help="Reset at the first logged 10%% step >= N (1..90)")
    p_int.add_argument("--port", required=True, help="Serial port for RTS reset and UART0 capture")
    p_int.add_argument("--serial-baud", type=int, default=DEFAULT_SERIAL_BAUD, help="UART0 baud")
    p_int.add_argument("--timeout", type=float, default=120.0, help="Download poll timeout (seconds)")
    p_int.add_argument("--boot-timeout", type=float, default=45.0, help="Post-reset capture timeout (seconds)")
    p_int.add_argument("--log-out", help="Optional path to save redacted serial log")
    p_int.add_argument("--dry-run", action="store_true", help="Print plan without touching hardware")
    p_int.set_defaults(func=cmd_interrupt)

    p_ref = sub.add_parser("refuse-unsigned", help="Verify update_now refuses when no trusted key exists")
    p_ref.add_argument("--ip", required=True, help="Device IPv4 address")
    p_ref.add_argument("--cert-fp", help="Expected TLS cert SHA-256 or >=8-byte LCD prefix (colons optional)")
    p_ref.add_argument("--timeout", type=float, default=20.0, help="Status poll timeout (seconds)")
    p_ref.add_argument("--dry-run", action="store_true", help="Print plan without touching hardware")
    p_ref.set_defaults(func=cmd_refuse_unsigned)

    return ap


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.self_test:
        return run_self_test()
    if not getattr(args, "cmd", None):
        parser.print_help()
        return 1
    try:
        return int(args.func(args))
    except (
        ValueError,
        FileNotFoundError,
        RuntimeError,
        subprocess.TimeoutExpired,
        urllib.error.URLError,
        TimeoutError,
        OSError,
    ) as exc:
        print(f"FAIL: {exc}")
        return 1


if __name__ == "__main__":
    sys.exit(main())
