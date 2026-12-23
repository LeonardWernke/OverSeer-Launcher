#!/usr/bin/env python3
"""Tests for scripts/link_app.py that need no PlatformIO and no board."""
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import link_app as la


def stops(f, *a):
    try:
        f(*a)
    except la.Stop:
        return True
    return False


def main():
    assert la.repo_address("owner/some.repo") == "https://github.com/owner/some.repo"
    assert la.repo_address("https://example.org/a/b.git") == "https://example.org/a/b.git"
    for bad in ("-x/y", "--upload-pack=x", "http://example.org/a", "file:///etc", "ext::sh -c x", "https://a/b c", "a"):
        assert la.repo_address(bad) is None, bad

    one = {"platformio": {}, "env:a": {}}
    two = {"platformio": {"default_envs": ["b"]}, "env:a": {}, "env:b": {}}
    assert la.pick_env(one, None) == "a" and la.pick_env(two, None) == "b" and la.pick_env(two, "a") == "a"
    assert la.pick_env({"env:s3": {}, "env:cyd": {}}, None) == "cyd"
    assert stops(la.pick_env, two, "c") and stops(la.pick_env, {"env:x": {}, "env:y": {}}, None)

    hn = la.look_at_code(la.strip_comments("""
        Arduino_DataBus *bus = new Arduino_HWSPI(2/*DC*/, 15/*CS*/, 14, 13, 12);
        // map(p.x, 1, 2, 0, 3)
        int tx = map(p.x, 200, 3900, 0, 320), ty = map(p.y, 240, 3900, 0, 240); WiFi.begin(a, b);"""))
    assert hn == {"wifi": True, "pins": la.DEFAULT_PINS, "raw": {"X0": 200, "X1": 3900, "Y0": 240, "Y1": 3900}}
    flags = la.link_flags(hn, 8088, "ab12")
    assert "-DOVERSEER_LINK_RAW_X1=3900" in flags and "-DOVERSEER_LINK_PIN='\"ab12\"'" in flags
    assert not any("LINK_PIN_SCLK" in f for f in flags)

    named = la.look_at_code("#define TFT_DC 27\nconst int CS = 5;\nArduino_ESP32SPI bus(TFT_DC, CS, 18, 23, 19);\n"
                            "map(p.x, 1, 2, 0, 9); map(p.x, 3, 4, 0, 9);")
    assert named["pins"] == {"dc": 27, "cs": 5, "sclk": 18, "mosi": 23, "miso": 19} and "raw" not in named
    assert "-DLINK_PIN_SCLK=18" in la.link_flags(named, 8088, None)
    assert la.look_at_code("Arduino_HWSPI bus(DC, 5, 18, 23, 19);")["pins"] is None
    assert not la.look_at_code("tft.init();")["wifi"]

    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        assert stops(la.find_project, t)
        for n in ("a", "b"):
            (t / n).mkdir()
            (t / n / "platformio.ini").write_text("")
            assert la.find_project(t) == t / "a" if n == "a" else stops(la.find_project, t)
        la.write_config(t / "x.ini", t / "a", t, "e", {"lib_deps": ["one", "two@1"], "build_flags": "-DA\n-DB"}, ["-DC"], None)
        text = (t / "x.ini").read_text()
        for line in ("extends = env:e", "    two@1", "    -DB", "    -DC", "    symlink://" + la.LINK.as_posix()):
            assert line + "\n" in text, line

        def image(chip):
            (t / "firmware.bin").write_bytes(bytes([0xE9]) + bytes(11) + bytes([chip, 0]) + bytes(20))
        elf = t / "firmware.elf"
        image(0)
        elf.write_bytes(b"_ZN11Arduino_TFT5beginEi\0_ZN19XPT2046_Touchscreen8getPointEv\0")
        assert la.check_result(t)[2:] == (["Arduino_GFX"], ["XPT2046_Touchscreen"])
        image(9)
        assert stops(la.check_result, t)
        image(0)
        elf.write_bytes(b"nothing")
        assert stops(la.check_result, t)
    print("PASS link app tool")


if __name__ == "__main__":
    main()
