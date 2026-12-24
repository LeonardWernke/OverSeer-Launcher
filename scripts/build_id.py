"""PlatformIO runs this before each build: puts the commit into rlp_build_id.h, for the screens that show it.

A "+" behind the commit means that files were changed since. Without Git the file says "unknown".
"""
import subprocess
from pathlib import Path

try:
    Import("env")  # noqa: F821  (PlatformIO)
    ROOT = Path(env.subst("$PROJECT_DIR"))  # noqa: F821
except NameError:
    ROOT = Path(__file__).resolve().parents[1]


def git(*args: str) -> str:
    try:
        r = subprocess.run(["git", "-C", str(ROOT), *args], capture_output=True, text=True)
    except OSError:
        return ""
    return r.stdout.strip() if r.returncode == 0 else ""


def commit() -> str:
    # Not the commit of a folder further up, when somebody builds from a ZIP file
    top = git("rev-parse", "--show-toplevel")
    if not top or Path(top).resolve() != ROOT.resolve():
        return "unknown"
    return git("rev-parse", "--short=7", "HEAD") + ("+" if git("status", "--porcelain", "-uno") else "")


out = ROOT / "firmware" / "configs" / "rlp_build_id.h"
text = f'#pragma once\n#define RLP_BUILD_COMMIT "{commit()}"\n'
if not out.is_file() or out.read_text(encoding="ascii") != text:
    out.write_text(text, encoding="ascii", newline="\n")
