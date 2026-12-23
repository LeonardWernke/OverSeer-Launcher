#!/usr/bin/env python3
"""Builds an open-source app with OverSeer Link: its screen and mouse input in the browser.

    python scripts/link_app.py C:/path/to/app
    python scripts/link_app.py owner/repo            (or a full https:// address)

The app needs a platformio.ini. Its files are not changed: the build uses a settings file of its own.
The result is a .bin file for OverSeer. See docs/APP_LINK.md.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LINK = ROOT / "link" / "OverSeerLink"
NORMAL_MAX = 0x290000 - 0x5000    # App space behind the launcher, without the app's settings
LARGE_MAX = 0x3CB000              # With the launcher's own space (needs an SD card)
DEFAULT_PINS = {"dc": 2, "cs": 15, "sclk": 14, "mosi": 13, "miso": 12}
DEFAULT_RAW = {"X0": 200, "X1": 3700, "Y0": 240, "Y1": 3800}
CODE = {".ino", ".c", ".cc", ".cpp", ".h", ".hpp"}


class Stop(Exception):
    """A problem that the user can solve. The text says how."""


def note(text):
    print("  " + text, flush=True)


def find_pio():
    here = Path(sys.executable).parent
    for name in ("pio.exe", "pio", "platformio.exe", "platformio"):
        if (here / name).is_file():
            return str(here / name)
    for p in (shutil.which("pio"), shutil.which("platformio"),
              Path.home() / ".platformio/penv/Scripts/pio.exe", Path.home() / ".platformio/penv/bin/pio"):
        if p and Path(p).is_file():
            return str(p)
    raise Stop("PlatformIO is missing. Install it with: pip install platformio")


def repo_address(text):
    """The https address for owner/repo or an address, None for anything else."""
    if re.fullmatch(r"[A-Za-z0-9][\w.-]*/[A-Za-z0-9_.-]+", text):
        return "https://github.com/" + text
    return text if re.fullmatch(r"https://[\w.-]+/[\w./~-]+", text) else None


def get_source(text, work):
    path = Path(text).expanduser()
    if path.is_dir():
        return path.resolve(), re.sub(r"[^\w.-]", "-", path.resolve().name)
    url = repo_address(text)
    if not url:
        raise Stop(f"Not a folder and not a repository: {text}")
    name = re.sub(r"\.git$", "", url.rstrip("/").rsplit("/", 1)[1])
    target = work / name / "source"
    if target.exists():
        note(f"Source: the copy from last time, {target} (delete it for a new one)")
    else:
        target.parent.mkdir(parents=True, exist_ok=True)
        if subprocess.run(["git", "clone", "--depth", "1", "--", url, str(target)]).returncode:
            raise Stop("The download failed. Check the address")
    return target, name


def find_project(folder):
    if (folder / "platformio.ini").is_file():
        return folder
    found = sorted(p.parent for p in folder.glob("*/platformio.ini"))
    if len(found) == 1:
        return found[0]
    if found:
        raise Stop("Several projects in it. Give the folder of one:\n    " + "\n    ".join(map(str, found)))
    raise Stop("No platformio.ini. A sketch for the Arduino IDE does not say which libraries it needs, "
               "so this tool cannot build it")


def read_config(pio, project):
    r = subprocess.run([pio, "project", "config", "--json-output", "-d", str(project)],
                       capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode:
        raise Stop("PlatformIO cannot read platformio.ini:\n" + (r.stderr or r.stdout).strip())
    return {name: dict(options) for name, options in json.loads(r.stdout)}


def pick_env(config, wanted):
    envs = [n[4:] for n in config if n.startswith("env:")]
    if wanted:
        if wanted in envs:
            return wanted
        raise Stop(f"No environment {wanted}. There are: " + ", ".join(envs))
    default = config.get("platformio", {}).get("default_envs") or []
    if isinstance(default, str):
        default = [d for d in re.split(r"[,\s]+", default) if d]
    default = [d for d in default if d in envs]
    for choice in (default, envs, [e for e in envs if re.search(r"2432s0?(24|28)|cyd", e, re.I)]):
        if len(choice) == 1:
            return choice[0]
    raise Stop("Choose the one for your board with --env: " + ", ".join(envs))


def as_list(value):
    if value is None:
        return []
    return [v.strip() for v in (value if isinstance(value, list) else str(value).split("\n")) if str(v).strip()]


def source_files(project, config):
    main = config.get("platformio", {})
    for folder in {main.get("src_dir") or "src", main.get("include_dir") or "include", main.get("lib_dir") or "lib"}:
        base = project / folder
        for p in sorted(base.rglob("*")) if base.is_dir() else []:
            if p.suffix.lower() in CODE and p.is_file():
                yield p


def strip_comments(text):
    return re.sub(r"/\*.*?\*/|//[^\n]*", " ", text, flags=re.S)


def numbers(text):
    """Names with a plain number: #define X 5, const int X = 5."""
    found = {}
    for pattern in (r"^[ \t]*#[ \t]*define[ \t]+(\w+)[ \t]+\(?(\d+)\)?[ \t]*$",
                    r"\b(?:const|constexpr)\b[\w \t]*?\b(\w+)[ \t]*=[ \t]*(\d+)[ \t]*;"):
        for name, value in re.findall(pattern, text, re.M):
            found[name] = int(value)
    return found


def look_at_code(text):
    """Display pins and touch limits as far as they are plain numbers. Unknown things are left out."""
    known = numbers(text)

    def value(word):
        word = word.strip()
        return int(word) if word.isdigit() else known.get(word)

    seen = {"wifi": bool(re.search(r"\bWiFi(Multi)?\s*\.\s*(begin|addAP)\b|autoConnect|WiFiManager", text))}
    m = re.search(r"\bArduino_(?:HWSPI|ESP32SPI\w*|SWSPI)\s*(?:\w+\s*)?\(([^()]*)\)", text)
    if m:
        pins = [value(v) for v in m.group(1).split(",")[:5]]
        if len(pins) == 5 and None not in pins:
            seen["pins"] = dict(zip(("dc", "cs", "sclk", "mosi", "miso"), pins))
        else:
            seen["pins"] = None
    raw = {}
    for axis in "xy":
        limits = {tuple(value(v) for v in found) for found in
                  re.findall(r"\bmap\s*\(\s*\w+\s*\.\s*" + axis + r"\s*,\s*(\w+)\s*,\s*(\w+)\s*,", text)}
        if len(limits) == 1 and None not in next(iter(limits)):
            raw[axis.upper() + "0"], raw[axis.upper() + "1"] = limits.pop()
    if len(raw) == 4:
        seen["raw"] = raw
    return seen


def link_flags(seen, port, pin):
    flags = [f"-DOVERSEER_LINK_PORT={port}"]
    if pin:
        flags.append(f"-DOVERSEER_LINK_PIN='\"{pin}\"'")
    if seen.get("pins") and seen["pins"] != DEFAULT_PINS:
        flags += [f"-DLINK_PIN_{k.upper()}={v}" for k, v in seen["pins"].items()]
    if seen.get("raw") and seen["raw"] != DEFAULT_RAW:
        flags += [f"-DOVERSEER_LINK_RAW_{k}={v}" for k, v in seen["raw"].items()]
    return flags


def write_config(path, project, work, env, options, flags, platform):
    """All settings of the app come from its own file; only these few are added to a copy of one environment."""
    lines = ["[platformio]", f"extra_configs = {(project / 'platformio.ini').as_posix()}",
             f"workspace_dir = {(work / 'pio').as_posix()}", "", "[env:overseer_link]", f"extends = env:{env}",
             "lib_deps ="]
    lines += ["    " + d for d in as_list(options.get("lib_deps")) + ["symlink://" + LINK.as_posix()]]
    lines += ["build_flags ="] + ["    " + f for f in as_list(options.get("build_flags")) + flags]
    # OverSeer gives an app the space it needs, whatever partition table the app was written for
    lines += [f"board_upload.maximum_size = {LARGE_MAX}"]
    if platform:
        lines += [f"platform = {platform}"]
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def check_result(build):
    """What the finished program really contains."""
    image, elf = build / "firmware.bin", build / "firmware.elf"
    head = image.read_bytes()[:16]
    if head[0] != 0xE9 or head[12] | head[13] << 8 != 0:
        raise Stop("The app is not for the ESP32 (it may be for an S2, S3 or C3). It cannot run on this board")
    names = elf.read_bytes()
    display = [n for n, s in (("TFT_eSPI", b"_ZN8TFT_eSPI4initEh"), ("Arduino_GFX", b"_ZN11Arduino_TFT5beginEi"))
               if s in names]
    if not display:
        raise Stop("The app uses neither TFT_eSPI nor Arduino_GFX. OverSeer Link cannot show its screen")
    touch = [n for n, s in (("XPT2046_Touchscreen", b"_ZN19XPT2046_Touchscreen8getPointEv"),
                            ("TFT_eSPI", b"_ZN8TFT_eSPI8getTouchEPtS0_t")) if s in names]
    return image, image.stat().st_size, display, touch


def run(args):
    work_all = Path(args.work).resolve() if args.work else ROOT / "build" / "link"
    print("1. Source")
    folder, name = get_source(args.app, work_all)
    project = find_project(folder)
    pio = find_pio()
    config = read_config(pio, project)
    env = pick_env(config, args.env)
    options = config["env:" + env]
    note(f"{project}, environment {env}")

    platform, framework = str(options.get("platform", "")), as_list(options.get("framework"))
    if "espressif32" not in platform.replace("platform-", "") or "arduino" not in " ".join(framework):
        raise Stop(f"Only Arduino apps for the ESP32 work (this one: {platform or '?'}, {', '.join(framework) or '?'})")
    scripts = as_list(options.get("extra_scripts"))
    if scripts and not args.allow_scripts:
        raise Stop("This app runs its own programs on your PC during the build: " + ", ".join(scripts) +
                   "\n    Read them first. If they are harmless, add --allow-scripts")

    print("2. Check")
    text = "\n".join(strip_comments(p.read_text(encoding="utf-8", errors="replace"))
                     for p in source_files(project, config))
    seen = look_at_code(text)
    if "pins" in seen and seen["pins"] is None:
        note("Display pins: not readable from the code, the usual ones of this board are used")
    elif seen.get("pins") and seen["pins"] != DEFAULT_PINS:
        note("Display pins: " + ", ".join(f"{k} {v}" for k, v in seen["pins"].items()))
    if seen.get("raw"):
        note("Touch limits from the code: X {X0}-{X1}, Y {Y0}-{Y1}".format(**seen["raw"]))
    if not seen["wifi"]:
        note("WARNING: the app does not seem to join a Wi-Fi network. Without one there is no live screen.")
        note("See OVERSEER_LINK_SSID in docs/APP_LINK.md")

    print("3. Build (the first time takes some minutes)")
    work = work_all / name
    work.mkdir(parents=True, exist_ok=True)
    ini = work / "link.ini"
    write_config(ini, project, work, env, options, link_flags(seen, args.port, args.pin), args.platform)
    command = [pio, "run", "-d", str(project), "-c", str(ini), "-e", "overseer_link"]
    log = work / "build.log"
    with open(log, "w", encoding="utf-8", errors="replace") as f:
        failed = subprocess.run(command, stdout=f, stderr=subprocess.STDOUT).returncode
    if failed:
        lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
        shown = [x for x in lines if re.search(r"\berror\b|undefined reference|Error:", x, re.I)][:8] or lines[-8:]
        raise Stop("The build failed:\n    " + "\n    ".join(shown) + f"\n    Everything: {log}\n"
                   "    If the errors are in a library, try another version of the tools: --platform espressif32@6.9.0")

    print("4. Result")
    image, size, display, touch = check_result(work / "pio" / "build" / "overseer_link")
    if size > LARGE_MAX:
        raise Stop(f"Too large: {size // 1024} KB. At most {LARGE_MAX // 1024} KB fit")
    out = Path(args.out).resolve() if args.out else work / f"{name}-link.bin"
    out.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(image, out)
    note(f"Display: {', '.join(display)}. Mouse: {'yes' if touch else 'no, the app has no touch library that Link knows'}")
    note(f"Size: {size // 1024} KB" + (" (large app: needs an SD card in the board)" if size > NORMAL_MAX else ""))
    data = project / (config.get("platformio", {}).get("data_dir") or "data")
    if data.is_dir() and any(data.iterdir()):
        note(f"WARNING: the app has data files in {data}. They are not in the .bin file")
    note(f"File: {out}")
    print(f"\nInstall it with OverSeer (web page > Apps, or the SD card), start it, let it join your Wi-Fi,\n"
          f"then open http://<address of the board>:{args.port}/")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("app", help="folder of the app, owner/repo on GitHub, or an https:// address")
    p.add_argument("--env", help="environment in platformio.ini, if there are several")
    p.add_argument("--port", type=int, default=8088, help="port of the page (default 8088)")
    p.add_argument("--pin", help="fixed PIN, 4 to 12 letters or digits (default: a new one at each start)")
    p.add_argument("--platform", help="other version of the tools, for example espressif32@6.9.0")
    p.add_argument("--out", help="name of the finished .bin file")
    p.add_argument("--work", help="folder for downloads and builds (default: build/link)")
    p.add_argument("--allow-scripts", action="store_true", help="let the app run its build scripts on this PC")
    args = p.parse_args()
    if not 1 <= args.port <= 65535 or args.port == 80:
        p.error("--port: 1 to 65535, not 80 (many apps use that themselves)")
    if args.pin and not re.fullmatch(r"[A-Za-z0-9]{4,12}", args.pin):
        p.error("--pin: 4 to 12 letters or digits")
    try:
        run(args)
    except Stop as e:
        print(f"\nSTOP: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
