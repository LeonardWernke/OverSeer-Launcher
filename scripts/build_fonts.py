#!/usr/bin/env python3
"""Makes the fonts of the launcher: LVGL's Montserrat, but only with the symbols that OverSeer shows.

LVGL's own files hold 61 symbols. The launcher and LVGL's keyboard use 16 of them, and the others cost
about 20 KB of flash. The new files define the same names as LVGL's, so the linker leaves LVGL's out.

Run this after LVGL changed or after a new LV_SYMBOL_... in the code: add it to SYMBOLS first, and to
k_lv_symbol_cps in firmware/ui/ui_text.c. scripts/host_tests.py checks all three.
"""

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LVGL = ROOT / "managed_components" / "lvgl__lvgl" / "src" / "font"
OUT = ROOT / "firmware" / "ui" / "fonts"
SIZES = (12, 14, 20)
KERN_SCALE = (6, 7, 10)  # For each size, of 16. These suit all three sizes best
SYMBOLS = {
    "OK": 0xF00C, "CLOSE": 0xF00D, "SETTINGS": 0xF013, "DOWNLOAD": 0xF019, "PLAY": 0xF04B,
    "LEFT": 0xF053, "RIGHT": 0xF054, "WARNING": 0xF071, "DIRECTORY": 0xF07B, "KEYBOARD": 0xF11C,
    "WIFI": 0xF1EB, "BACKSPACE": 0xF55A, "NEW_LINE": 0xF8A2,
}
OTHERS = (0xB0, 0x2022)  # Degree, and LV_SYMBOL_BULLET
ASCII = range(0x20, 0x7F)


def numbers(text: str) -> list:
    return [int(n, 0) for n in re.findall(r"-?(?:0x[0-9a-fA-F]+|\d+)", re.sub(r"/\*.*?\*/", "", text, flags=re.S))]


def table(src: str, name: str) -> list:
    return numbers(re.search(re.escape(name) + r"\[\] = \{(.*?)\n\};", src, re.S)[1])


def rows(values: list, fmt: str = "{}") -> str:
    out, line = [], "   "
    for v in values:
        item = " " + fmt.format(v) + ","
        if len(line) + len(item) > 116:
            out.append(line)
            line = "   "
        line += item
    return "\n".join(out + [line])


def shared_kerning(fonts: list) -> list:
    """One table for all sizes, 3 KB each saved. LVGL multiplies its values with KERN_SCALE / 16 and rounds.
    Every value is the one that keeps the most letter pairs on the same pixel as LVGL's own tables."""
    left, right, left_n, right_n = fonts[0]["left"], fonts[0]["right"], fonts[0]["left_n"], fonts[0]["right_n"]
    if any((f["left"], f["right"], f["left_n"], f["right_n"]) != (left, right, left_n, right_n) for f in fonts):
        raise SystemExit("The fonts sort their letters in different ways: they cannot share the kerning")
    known, out, moved_pairs = {}, [], 0

    def best(cls: int, values: tuple) -> tuple:
        def cost(v: int) -> tuple:
            moved = off = 0
            for f, scale, want in zip(fonts, KERN_SCALE, values):
                got = v * scale >> 4
                off += abs(got - want)
                moved += sum((a + got + 8) >> 4 != (a + want + 8) >> 4 for a, c in zip(f["adv"], left) if c == cls)
            return moved, off, abs(v), v
        v = min(range(-128, 128), key=cost)
        return v, cost(v)[0]

    for n in range(left_n * right_n):
        key = (n // right_n + 1, tuple(f["kern"][n] for f in fonts))
        if key not in known:
            known[key] = best(*key)
        out.append(known[key][0])
        moved_pairs += known[key][1] * right.count(n % right_n + 1)
    if moved_pairs > 1:
        raise SystemExit(f"KERN_SCALE does not suit these fonts: {moved_pairs} letter pairs move by a pixel")
    return out


def read(size: int) -> dict:
    src = (LVGL / f"lv_font_montserrat_{size}.c").read_text(encoding="utf-8")
    bitmap = table(src, "glyph_bitmap")
    keys = ("bitmap_index", "adv_w", "box_w", "box_h", "ofs_x", "ofs_y")
    glyphs = [tuple(int(v) for v in m) for m in re.findall(
        r"\{" + r", ".join(rf"\.{k} = (-?\d+)" for k in keys) + r"\}", src)]
    codes = [0] + list(ASCII) + [0xB0 + n for n in table(src, "unicode_list_1")]
    if len(codes) != len(glyphs) or ".bpp = 4" not in src or ".bitmap_format = 0" not in src:
        raise SystemExit(f"lv_font_montserrat_{size}.c is built in another way than expected")
    left, right = table(src, "kern_left_class_mapping"), table(src, "kern_right_class_mapping")
    kern = table(src, "kern_class_values")
    left_n, right_n = (int(re.search(rf"\.{k}_class_cnt\s*=\s*(\d+)", src)[1]) for k in ("left", "right"))
    if len(kern) != left_n * right_n or len(left) != len(glyphs) or len(right) != len(glyphs):
        raise SystemExit(f"lv_font_montserrat_{size}.c: unexpected kerning tables")
    line_h, base = (int(re.search(rf"\.{k} = (\d+)", src)[1]) for k in ("line_height", "base_line"))
    under_pos, under_h = (int(re.search(rf"\.underline_{k} = (-?\d+)", src)[1]) for k in ("position", "thickness"))

    extra = sorted(OTHERS + tuple(SYMBOLS.values()))
    keep = [0] + [codes.index(c) for c in list(ASCII) + extra]
    data, dsc = [], []
    for i in keep:
        g = glyphs[i]
        size_b = (g[2] * g[3] + 1) // 2
        dsc.append((len(data),) + g[1:])
        data += bitmap[g[0]:g[0] + size_b]
    return {"size": size, "data": data, "dsc": dsc, "keys": keys, "extra": extra, "kern": kern, "adv": [g[1] for g in dsc],
            "left": [left[i] for i in keep], "right": [right[i] for i in keep], "left_n": left_n, "right_n": right_n,
            "line_h": line_h, "base": base, "under_pos": under_pos, "under_h": under_h}


def font_c(f: dict) -> str:
    size, extra = f["size"], f["extra"]
    dsc_txt = "\n".join("    {" + ", ".join(f".{k} = {v}" for k, v in zip(f["keys"], g)) + "}," for g in f["dsc"])
    return f"""/* Made by scripts/build_fonts.py from LVGL's lv_font_montserrat_{size}.c. Do not edit.
 * Montserrat Medium (SIL Open Font License 1.1), symbols from Font Awesome 5 Free (SIL Open Font License 1.1). */
#include "font_kern.h"

static const uint8_t glyph_bitmap[] = {{
{rows(f["data"], "0x{:x}")}
}};

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {{
{dsc_txt}
}};

static const uint16_t unicode_list[] = {{
{rows([c - extra[0] for c in extra], "0x{:x}")}
}};

static const lv_font_fmt_txt_cmap_t cmaps[] = {{
    {{ .range_start = {ASCII[0]}, .range_length = {len(ASCII)}, .glyph_id_start = 1,
      .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY }},
    {{ .range_start = {extra[0]}, .range_length = {extra[-1] - extra[0] + 1}, .glyph_id_start = {len(ASCII) + 1},
      .unicode_list = unicode_list, .list_length = {len(extra)}, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY }},
}};

static lv_font_fmt_txt_glyph_cache_t cache;
static const lv_font_fmt_txt_dsc_t font_dsc = {{
    .glyph_bitmap = glyph_bitmap, .glyph_dsc = glyph_dsc, .cmaps = cmaps, .kern_dsc = &rlp_kern_classes,
    .kern_scale = {KERN_SCALE[SIZES.index(size)]}, .cmap_num = 2, .bpp = 4, .kern_classes = 1, .cache = &cache,
}};

const lv_font_t lv_font_montserrat_{size} = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt, .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = {f["line_h"]}, .base_line = {f["base"]}, .subpx = LV_FONT_SUBPX_NONE,
    .underline_position = {f["under_pos"]}, .underline_thickness = {f["under_h"]}, .dsc = &font_dsc,
}};
"""


def kern_c(fonts: list) -> str:
    f = fonts[0]
    return f"""/* Made by scripts/build_fonts.py from LVGL's lv_font_montserrat_*.c. Do not edit.
 * The kerning of Montserrat Medium (SIL Open Font License 1.1), for all sizes. */
#include "font_kern.h"

static const uint8_t kern_left[] = {{
{rows(f["left"])}
}};

static const uint8_t kern_right[] = {{
{rows(f["right"])}
}};

static const int8_t kern_values[] = {{
{rows(shared_kerning(fonts))}
}};

const lv_font_fmt_txt_kern_classes_t rlp_kern_classes = {{
    .class_pair_values = kern_values, .left_class_mapping = kern_left, .right_class_mapping = kern_right,
    .left_class_cnt = {f["left_n"]}, .right_class_cnt = {f["right_n"]},
}};
"""


def build() -> dict:
    """Name and text of each file"""
    fonts = [read(s) for s in SIZES]
    return {**{f"font_{f['size']}.c": font_c(f) for f in fonts}, "font_kern.c": kern_c(fonts)}


if __name__ == "__main__":
    OUT.mkdir(parents=True, exist_ok=True)
    for name, text in build().items():
        (OUT / name).write_text(text, encoding="ascii", newline="\n")
        print((OUT / name).relative_to(ROOT))
