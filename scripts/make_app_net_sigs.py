#!/usr/bin/env python3
"""Writes firmware/core/app_manager/net_sigs.h: how to recognise the functions that app_net/module.c calls.

    python scripts/make_app_net_sigs.py v4.4.7=path/to/libs v4.4.6=path/to/other/libs ...

Each folder holds liblwip.a and libfreertos.a of one ESP32 release of Arduino-ESP32 (in its zip under
tools/sdk/esp32/lib). The text before "=" is how the ESP-IDF version of an app built with it starts.
Versions with the same code share one entry. Needs pyelftools.

A function is known by a hash of its instructions without what the linker changes: addresses, short and
long forms of a call, narrow and wide forms, filling. The rules are the same as in app_net_logic.c, and
tests/test_app_net.c compares the two.
"""

import io
import struct
import sys
from pathlib import Path

from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "firmware" / "core" / "app_manager" / "net_sigs.h"
# The order is that of net_fn_t in app_net_logic.h
NEEDED = ["tcpip_thread", "xTaskCreatePinnedToCore", "vTaskDelay", "lwip_socket", "lwip_bind", "lwip_listen",
          "lwip_accept", "lwip_recvfrom", "lwip_send", "lwip_close", "lwip_fcntl"]
HELPERS = ["sys_thread_new", "vTaskDelete"]  # Only to confirm the others
L32I, S32I, ADD, ADDI, MOVI, BRZ, OR, RET, RETW, N, N13, L32R, CALL, J, BI, ENTRY, BX, B7, LS, CALLX, W = range(1, 22)
MASK = (1 << 64) - 1


def tok(kind: int, *fields: tuple[int, int]) -> int:
    v = 0
    for value, bits in fields:
        v = v << bits | (value & ((1 << bits) - 1))
    return kind << 24 | v


def decode(b: bytes, o: int):
    """(token or None, length, call target relative to the code or None, literal of l32r or None)"""
    x, y = b[o], b[o + 1]
    op, t, s, r = x & 15, x >> 4, y & 15, y >> 4
    if op == 8:
        return tok(L32I, (t, 4), (s, 4), (r * 4, 10)), 2, None, None
    if op == 9:
        return tok(S32I, (t, 4), (s, 4), (r * 4, 10)), 2, None, None
    if op == 10:
        return tok(ADD, (r, 4), (s, 4), (t, 4)), 2, None, None
    if op == 11:
        return tok(ADDI, (r, 4), (s, 4), (t or -1, 8)), 2, None, None
    if op == 12:
        if t < 8:
            v = (t & 7) << 4 | r
            return tok(MOVI, (s, 4), (v - 128 if v >= 96 else v, 12)), 2, None, None
        return tok(BRZ, (0 if t < 12 else 1, 4), (s, 4)), 2, None, None
    if op == 13:
        if r == 0:
            return tok(OR, (t, 4), (s, 4), (s, 4)), 2, None, None
        if r == 15:
            if t == 3:
                return None, 2, None, None
            return tok(RET) if t == 0 else tok(RETW) if t == 1 else tok(N, (t, 8), (s, 8)), 2, None, None
        return tok(N13, (r, 4), (t, 4), (s, 4)), 2, None, None
    if op > 13:
        return tok(N, (x, 8), (y, 8)), 2, None, None
    z = b[o + 2]
    w = x | y << 8 | z << 16
    if op == 1:
        return tok(L32R, (t, 4)), 3, None, w >> 8
    if op == 5:
        off = w >> 6
        off -= 0x40000 if off & 0x20000 else 0
        return tok(CALL, (x >> 4 & 3, 4)), 3, (o & ~3) + 4 + 4 * off, None
    if op == 6:
        n, m = x >> 4 & 3, x >> 6
        if n == 0:
            return tok(J), 3, None, None
        if n == 1:
            return tok(BRZ, (m, 4), (s, 4)), 3, None, None
        if n == 3 and m == 0:
            return tok(ENTRY, (s, 4), (w >> 12, 12)), 3, None, None
        return tok(BI if n == 2 else BX, (m, 4), (s, 4), (r, 4)), 3, None, None
    if op == 7:
        return tok(B7, (r, 4), (s, 4), (t, 4)), 3, None, None
    if op == 2:
        if r == 10:
            return tok(MOVI, (t, 4), (s << 8 | z, 12)), 3, None, None
        if r == 2:
            return tok(L32I, (t, 4), (s, 4), (z * 4, 10)), 3, None, None
        if r == 6:
            return tok(S32I, (t, 4), (s, 4), (z * 4, 10)), 3, None, None
        if r == 12:
            return tok(ADDI, (t, 4), (s, 4), (z, 8)), 3, None, None
        return tok(LS, (r, 4), (t, 4), (s, 4), (z, 8)), 3, None, None
    if op == 0:
        if w == 0x0020F0:
            return None, 3, None, None
        if w == 0x80:
            return tok(RET), 3, None, None
        if w == 0x90:
            return tok(RETW), 3, None, None
        if w & 0xFFF0CF == 0xC0:
            return tok(CALLX, (x >> 4 & 3, 4), (s, 4)), 3, None, None
        if z == 0x80:
            return tok(ADD, (r, 4), (s, 4), (t, 4)), 3, None, None
        if z == 0x20:
            return tok(OR, (r, 4), (s, 4), (t, 4)), 3, None, None
    return tok(W, (w, 24)), 3, None, None


def flow(b: bytes, o: int):
    """(target of a jump inside the function or None, whether the next instruction follows)"""
    x, y = b[o], b[o + 1]
    op = x & 15
    if op == 12 and x >> 4 >= 8:
        return o + 4 + ((x >> 4 & 3) << 4 | y >> 4), True
    if op == 13:
        return None, not (y == 0xF0 and x >> 4 < 2)
    if op >= 8:
        return None, True
    w = x | y << 8 | b[o + 2] << 16
    short = b[o + 2] - 256 if b[o + 2] > 127 else b[o + 2]
    if op == 6:
        n, m = x >> 4 & 3, x >> 6
        if n == 0:
            return o + 4 + (w >> 6) - (0x40000 if w >> 23 else 0), False
        if n == 1:
            return o + 4 + (w >> 12) - (0x1000 if w >> 23 else 0), True
        if n == 3 and m == 0:
            return None, True
        if n == 3 and m == 1 and y >> 4 >= 8:
            return o + 4 + b[o + 2], True
        return o + 4 + short, True
    if op == 7:
        return o + 4 + short, True
    return None, w not in (0x80, 0x90) and w & 0xFFF0FF != 0xA0


def walk(b: bytes, o: int, end: int):
    """All instructions of a function: (token, offset). l32r aX with callx aX counts as a call."""
    out, ahead = [], set()
    while o < end - 1:
        t, n, _, _ = decode(b, o)
        to, on = flow(b, o)
        if to is not None and to > o:
            ahead.add(to)
        if t is not None and t != tok(OR, (1, 4), (1, 4), (1, 4)):
            reg = t & 15
            if t >> 24 == CALLX and out and out[-1][0] == tok(L32R, (reg, 4)):
                out[-1] = (tok(CALL, (t >> 4 & 15, 4)), out[-1][1])
            else:
                out.append((t, o))
        o += n
        if not on:
            later = [a for a in ahead if a >= o]
            if not later:
                break
            o = min(later)
    return out


def hash_of(tokens) -> int:
    h = 0xCBF29CE484222325
    for t in tokens:
        h = ((h ^ t) * 0x100000001B3) & MASK
    return h


def members(path: Path):
    d, o = path.read_bytes(), 8
    while o + 60 <= len(d):
        n = int(d[o + 48:o + 58])
        yield d[o + 60:o + 60 + n]
        o += 60 + n + (n & 1)


def functions(folder: Path, names: list[str]) -> dict:
    """name -> (imm of entry, number of tokens, hash, [name called by each call])"""
    found = {}
    for lib in ("liblwip.a", "libfreertos.a"):
        for m in members(folder / lib):
            if m[:4] != b"\x7fELF":
                continue
            elf = ELFFile(io.BytesIO(m))
            sym = elf.get_section_by_name(".symtab")
            for y in sym.iter_symbols() if sym else ():
                if y.name not in names or y["st_info"]["type"] != "STT_FUNC" or not isinstance(y["st_shndx"], int):
                    continue
                sec = elf.get_section(y["st_shndx"])
                rel = elf.get_section_by_name(".rela" + sec.name)
                to = {r["r_offset"]: sym.get_symbol(r["r_info_sym"]).name for r in rel.iter_relocations()} if rel else {}
                code = walk(sec.data(), y["st_value"], y["st_value"] + y["st_size"])
                toks = [t for t, _ in code]
                assert toks[0] >> 24 == ENTRY, y.name
                calls = [to.get(o, "") for t, o in code if t >> 24 == CALL]
                found[y.name] = (toks[0] & 0xFFF, len(toks), hash_of(toks), calls)
    return found


def main() -> None:
    sets: dict = {}
    order = NEEDED + HELPERS
    for arg in sys.argv[1:]:
        version, folder = arg.split("=", 1)
        f = functions(Path(folder), order)
        missing = [n for n in order if n not in f]
        if missing:
            raise SystemExit(f"{version}: not found: {missing}")
        sigs = tuple(f[n][:3] for n in order)
        # Calls to one function must lead to one address: groups of at least two, or to a known function
        uses: dict[str, list] = {}
        for i, n in enumerate(order):
            for k, name in enumerate(f[n][3]):
                if name:
                    uses.setdefault(name, []).append((i, k))
        rules, group = [], len(order)
        for name in sorted(uses):
            # Two calls per function are enough
            u = [(i, k) for j, (i, k) in enumerate(uses[name]) if sum(1 for a, _ in uses[name][:j] if a == i) < 2]
            if name in order:
                rules += [(i, k, order.index(name)) for i, k in u]
            elif len({i for i, _ in u}) > 1:
                rules += [(i, k, group) for i, k in u]
                group += 1
        sets.setdefault((sigs, tuple(sorted(rules))), []).append(version)
        seen = {i for i, _, _ in rules} | {g for _, _, g in rules}
        print(version, "without a second proof:", [n for i, n in enumerate(order) if i not in seen], "groups:", group)
    if not sets:
        raise SystemExit(__doc__)
    s = ["#pragma once", "/* Made by scripts/make_app_net_sigs.py from the libraries of Arduino-ESP32. Do not edit. */",
         '#include "app_manager/app_net_logic.h"', ""]
    for n, ((sigs, rules), versions) in enumerate(sets.items()):
        s.append(f"static const net_sig_t k_net_sigs_{n}[NET_FN_ALL] = {{")
        s += [f"    {{ 0x{h:016x}ULL, {count}U, {imm}U }}, /* {name} */" for (imm, count, h), name in zip(sigs, order)]
        s.append("};")
        s.append(f"static const net_rule_t k_net_rules_{n}[] = {{")
        s += ["    " + " ".join(f"{{ {a}, {b}, {c} }}," for a, b, c in rules[i:i + 8]) for i in range(0, len(rules), 8)]
        s.append("};")
    s.append("static const net_lib_t k_net_libs[] = {")
    for n, (_, versions) in enumerate(sets.items()):
        s += [f'    {{ "{v}", k_net_sigs_{n}, k_net_rules_{n}, sizeof(k_net_rules_{n}) / sizeof(k_net_rules_{n}[0]) }},' for v in versions]
    s.append("};")
    OUT.write_text("\n".join(s) + "\n", encoding="ascii", newline="\n")
    print(f"{OUT.name}: {len(sys.argv) - 1} versions, {len(sets)} different")


if __name__ == "__main__":
    main()
