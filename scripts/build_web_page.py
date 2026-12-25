#!/usr/bin/env python3
"""Packs firmware/core/web_ui/page/index.html into web_page.h, and catalog/apps.json into
the page and into app_info_table.h (for the screen of the board).

Run this after every change of the page or of the app descriptions. The page is stored gzip-compressed.
The Content-Security-Policy allows only the page's own script, by its hash.
"""

import base64
import gzip
import hashlib
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WEB = ROOT / "firmware" / "core" / "web_ui"
PAGE = WEB / "page" / "index.html"
HEADER = WEB / "web_page.h"
APPS = ROOT / "catalog" / "apps.json"
APP_HEADER = ROOT / "firmware" / "core" / "app_manager" / "app_info_table.h"
APP_LIST_HOST = "https://api.launcherhub.net"
SEARCH_HOST = "https://api.github.com https://gitlab.com https://archive.org https://registry.npmjs.org https://data.jsdelivr.com"
VIEWER = ROOT / "tools" / "app_screen.html"


def read_apps() -> list:
    apps = json.loads(APPS.read_text(encoding="ascii"))
    if len({a["fid"] for a in apps}) != len(apps):
        raise SystemExit("apps.json: the same app is listed twice")
    for a in apps:
        if not re.fullmatch(r"[A-Za-z0-9]{1,39}", a["fid"]) or not 0 < len(a["about"]) <= 110:
            raise SystemExit(f"apps.json: bad fid or description: {a['name']}")
        if a["project"] and not a["project"].startswith("https://github.com/"):
            raise SystemExit(f"apps.json: bad project address: {a['name']}")
        if "swap" in a:
            sw = a["swap"]
            if (not isinstance(sw, list) or len(sw) != 2 or
                    not all(isinstance(s, str) and re.fullmatch(r"[A-Za-z0-9_.-]{4,40}", s) for s in sw)):
                raise SystemExit(f"apps.json: bad swap: {a['name']}")
        if "url" in a:
            u = a["url"]
            if (not isinstance(u, str) or not u.startswith("https://") or
                    len(u) >= 230 or not u.endswith(".bin")):
                raise SystemExit(f"apps.json: bad url: {a['name']}")
        if "author" in a:
            au = a["author"]
            if not isinstance(au, str) or not 0 < len(au) < 24:
                raise SystemExit(f"apps.json: bad author: {a['name']}")
    return sorted(apps, key=lambda a: a["fid"])


def app_table() -> str:
    def row(a: dict) -> str:
        sw = a.get("swap")
        fr = json.dumps(sw[0]) if sw else "NULL"
        to = json.dumps(sw[1]) if sw else "NULL"
        url = json.dumps(a["url"]) if "url" in a else "NULL"
        author = json.dumps(a["author"]) if "author" in a else "NULL"
        project = json.dumps(a["project"].removeprefix("https://")) if a["project"] else "NULL"
        return (f"    {{ {json.dumps(a['fid'])}, {json.dumps(a['name'])}, "
                f"{json.dumps(a['about'])}, {fr}, {to}, {url}, {author}, {project} }},\n")
    rows = "".join(row(a) for a in read_apps())
    return ("#pragma once\n/* Made by scripts/build_web_page.py from catalog/apps.json. Do not edit. */\n\n"
            "static const struct { const char *fid; const char *name; const char *about; "
            "const char *from; const char *to; const char *url; const char *author; const char *project; } k_app_info[] = {\n" + rows + "};\n")


def smaller(page: bytes) -> bytes:
    """Without comments that fill whole lines, indentation and empty lines. Nothing here depends on them."""
    page = re.sub(rb"(?ms)^[ \t]*/\*(?!APP_INFO)(?:(?!\*/).)*\*/[ \t]*\n", b"", page)
    return re.sub(rb"(?m)^[ \t]+|^\n", b"", page)


def with_scripts(name: str, parts: tuple) -> bytes:
    """A page with the script files of the same folder put in at their marks."""
    page = (PAGE.parent / name).read_bytes().replace(b"\r\n", b"\n")
    for part in parts:
        mark = f"/*{part.upper()}_JS*/".encode()
        if page.count(mark) != 1:
            raise SystemExit(f"{name} must have exactly one {mark.decode()} mark")
        page = page.replace(mark, (PAGE.parent / f"{part}.js").read_bytes().replace(b"\r\n", b"\n").rstrip())
    page.decode("ascii")
    return page


def read_viewer() -> bytes:
    """The screen of a finished app as one file that needs nothing else."""
    return with_scripts("app_screen.html", ("monitor",))


def read_page() -> bytes:
    page = smaller(with_scripts("index.html", ("search", "monitor")))
    mark = b"{/*APP_INFO*/}"
    if page.count(mark) != 1:
        raise SystemExit("The page must have exactly one APP_INFO mark")
    def row(a: dict) -> list:
        r = [a["about"], a["project"].removeprefix("https://github.com/"), *a.get("swap", [])]
        if "url" in a or "author" in a or "swap" in a:
            if len(r) == 2:
                r += ["", ""]
            r += [a.get("url", ""), a.get("author", ""), a["name"]]
        return r
    info = {a["fid"]: row(a) for a in read_apps()}
    return page.replace(mark, json.dumps(info, separators=(",", ":")).replace("<", "\\u003c").encode("ascii"))


def csp(page: bytes) -> str:
    scripts = re.findall(rb"<script>(.*?)</script>", page, re.S)
    if len(scripts) != 1:
        raise SystemExit("The page must have exactly one inline script")
    digest = base64.b64encode(hashlib.sha256(scripts[0]).digest()).decode()
    return (f"default-src 'none'; script-src 'sha256-{digest}'; style-src 'unsafe-inline'; "
            f"img-src data:; connect-src 'self' {APP_LIST_HOST} {SEARCH_HOST}; base-uri 'none'; form-action 'none'; frame-ancestors 'none'")


def packed(page: bytes) -> bytes:
    """zopfli (pip install zopfli) finds shorter codes for the same gzip format: 1.2 KB less flash."""
    try:
        from zopfli.gzip import compress
    except ImportError:
        print("zopfli is not installed: the page takes about 1 KB more flash")
        return gzip.compress(page, 9, mtime=0)
    return compress(page, numiterations=100)


def main() -> None:
    APP_HEADER.write_text(app_table(), encoding="ascii", newline="\n")
    VIEWER.parent.mkdir(exist_ok=True)
    VIEWER.write_bytes(read_viewer())
    page = read_page()
    data = packed(page)
    rows = [", ".join(f"0x{b:02x}" for b in data[i:i + 20]) for i in range(0, len(data), 20)]
    HEADER.write_text(
        "#pragma once\n/* Made by scripts/build_web_page.py from page/index.html. Do not edit. */\n#include <stdint.h>\n\n"
        f'#define RLP_WEB_PAGE_CSP "{csp(page)}"\n\n'
        "static const uint8_t k_web_page_gz[] = {\n    " + ",\n    ".join(rows) + ",\n};\n",
        encoding="ascii", newline="\n")
    print(f"{len(page)} B page, {len(data)} B compressed")


if __name__ == "__main__":
    main()
