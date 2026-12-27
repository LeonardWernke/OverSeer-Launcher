#!/usr/bin/env python3
"""Host-side automated verification suite for OverSeer."""

import hashlib
import json
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.exceptions import InvalidSignature

ROOT = Path(__file__).resolve().parents[1]
PART = ROOT / "partitions" / "partitions_overseer_4mb.csv"
BIN  = ROOT / ".pio" / "build" / "cyd_2432s024r_phase1" / "firmware.bin"
BL   = ROOT / ".pio" / "build" / "cyd_2432s024r_phase1" / "bootloader.bin"
SDK  = ROOT / "sdkconfig.cyd_2432s024r_phase1"


def test_partitions() -> dict[str, int]:
    prev = 0x9000
    sizes: dict[str, int] = {}
    for raw in PART.read_text().splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        name, ptype, subtype, off_s, sz_s = [c.strip() for c in line.split(",")[:5]]
        off, sz = int(off_s, 16), int(sz_s, 16)
        assert off >= prev and off + sz <= 0x400000
        if ptype == "app":
            assert off % 0x10000 == 0 and sz % 0x10000 == 0
        sizes[name] = sz
        prev = off + sz
    assert prev == 0x400000, f"Partitions end at {hex(prev)}, expected 0x400000"
    assert sizes["ota_0"] == 0x150000 and sizes["ota_1"] == 0x290000 and sizes["seerfs"] == 0x10000
    print("  PASS partitions (launcher 1344 KB / app space 2624 KB aligned, seerfs present, total 4 MB)")
    return sizes


def test_sdkconfig() -> None:
    if not SDK.is_file():
        print("  SKIP sdkconfig (not built yet)")
        return
    txt = SDK.read_text()
    for flag in [
        "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y",
        "CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y",
        "CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y",
        "CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE=4096",
        "CONFIG_ESP_MAIN_TASK_STACK_SIZE=6144",
        "CONFIG_ESP_HTTP_CLIENT_ENABLE_HTTPS=y",
        "CONFIG_ESP_HTTPS_SERVER_ENABLE=y",
        "CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y",
        "CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_MAX_CERTS=200",
        "CONFIG_MBEDTLS_DYNAMIC_BUFFER=y",
        "CONFIG_LWIP_SNTP_MAX_SERVERS=2",
        "CONFIG_LV_COLOR_16_SWAP=y",
        "CONFIG_LV_USE_KEYBOARD=y",
        "CONFIG_LV_USE_TEXTAREA=y",
        "CONFIG_LV_FONT_MONTSERRAT_12=y",
        "CONFIG_LV_FONT_MONTSERRAT_20=y",
        "# CONFIG_LV_USE_CHART is not set",
        "# CONFIG_LV_USE_CALENDAR is not set",
    ]:
        assert flag in txt, f"Missing Kconfig flag: {flag}"
    print("  PASS sdkconfig security/TLS/SNTP/stack/rollback/LVGL flags")


def test_binary(sizes: dict[str, int]) -> None:
    if not BIN.is_file():
        print("  SKIP binary (not built yet)")
        return
    data = BIN.read_bytes()
    assert data[0] == 0xE9
    assert b"RLP_DRILL_BUILD" not in data, "Normal firmware.bin must not contain RLP_DRILL_BUILD marker!"
    assert len(data) <= sizes["ota_0"], f"Overflow: {len(data)} > {sizes['ota_0']}"
    desc_magic = struct.unpack_from("<I", data, 0x20)[0]
    assert desc_magic == 0xABCD5432
    ver = data[0x30:0x50].split(b"\x00", 1)[0].decode("ascii", "replace")
    pct = 100.0 * len(data) / sizes["ota_0"]
    rem_kb = (sizes["ota_0"] - len(data)) / 1024
    # The home slot holds only the launcher: warn >= 92%, hard fail > 95% (keeps ~70 KB for fixes)
    assert pct <= 95.0, f"Hard release budget exceeded: {pct:.1f}% > 95.0% ({rem_kb:.0f} KB free)"
    warn = " [WARN >=92%]" if pct >= 92.0 else ""
    print(f"  PASS firmware.bin: {len(data)} B ({pct:.1f}% of ota_0, {rem_kb:.0f} KB free, budget<=95%) ver={ver}{warn}")
    if BL.is_file():
        assert len(BL.read_bytes()) <= 0x7000
        print(f"  PASS bootloader.bin: {len(BL.read_bytes())} B")


def test_manifest_and_signature_rejection() -> None:
    with tempfile.TemporaryDirectory() as td:
        td_p = Path(td)
        subprocess.check_call([sys.executable, str(ROOT / "scripts" / "sign_release.py"),
                               "--keygen", "--out-dir", td], stdout=subprocess.DEVNULL)
        fake_fw = td_p / "rl_phantom_24.bin"
        payload = bytes([0xE9]) + b"rl-phantom-signed-test-firmware-payload-0123456789ABCDEF"
        fake_fw.write_bytes(payload)
        man_path = td_p / "manifest.json"
        subprocess.check_call([sys.executable, str(ROOT / "scripts" / "generate_manifest.py"),
                               "--bin", str(fake_fw), "--version", "2.1.0", "--build", "210",
                               "--key", str(td_p / "release_priv.pem"), "--out", str(man_path)],
                              stdout=subprocess.DEVNULL)
        man = json.loads(man_path.read_text())
        assert man["target_board"] == "ESP32-2432S024R"
        assert man["binary_size"] == len(payload)
        assert man["sha256"] == hashlib.sha256(payload).hexdigest()
        sig_path = td_p / man["signature_filename"]
        assert sig_path.is_file()
        sig = sig_path.read_bytes()
        pub = serialization.load_pem_public_key((td_p / "release_pub.pem").read_bytes())

        # Valid payload & signature must PASS
        pub.verify(sig, payload, ec.ECDSA(hashes.SHA256()))

        # Corrupted payload (1-bit flip) must FAIL SHA-256 & ECDSA
        bad_payload = bytearray(payload)
        bad_payload[-1] ^= 0x01
        assert hashlib.sha256(bad_payload).hexdigest() != man["sha256"]
        try:
            pub.verify(sig, bytes(bad_payload), ec.ECDSA(hashes.SHA256()))
            raise AssertionError("Corrupted payload unexpectedly passed ECDSA!")
        except InvalidSignature:
            pass

        # Tampered signature must FAIL ECDSA
        bad_sig = bytearray(sig)
        bad_sig[-1] ^= 0xFF
        try:
            pub.verify(bytes(bad_sig), payload, ec.ECDSA(hashes.SHA256()))
            raise AssertionError("Tampered signature unexpectedly passed ECDSA!")
        except InvalidSignature:
            pass

        # Wrong public key (simulating untrusted/rotated/revoked mismatch) must FAIL ECDSA
        other_pub = ec.generate_private_key(ec.SECP256R1()).public_key()
        try:
            other_pub.verify(sig, payload, ec.ECDSA(hashes.SHA256()))
            raise AssertionError("Wrong public key unexpectedly passed ECDSA!")
        except InvalidSignature:
            pass
    print("  PASS manifest generation + ECDSA verify + corrupt/tampered/wrong-key rejection")


def test_hardening_invariants() -> None:
    # 1. OTA transaction logic exists with all required Foundation v1.0 states
    txn_h = (ROOT / "firmware" / "core" / "update_manager" / "ota_txn_logic.h").read_text()
    for st in [
        "RLP_TXN_IDLE", "RLP_TXN_REQUESTED", "RLP_TXN_DOWNLOADING",
        "RLP_TXN_DOWNLOADED", "RLP_TXN_HASH_VERIFIED", "RLP_TXN_SIGNATURE_VERIFIED",
        "RLP_TXN_READY_TO_INSTALL", "RLP_TXN_INSTALLING", "RLP_TXN_PENDING_VERIFY",
        "RLP_TXN_HEALTH_CHECK", "RLP_TXN_COMMITTED", "RLP_TXN_ABORTED", "RLP_TXN_ROLLED_BACK",
    ]:
        assert st in txn_h, f"Missing OTA txn state: {st}"

    # 2. Crypto P-256 curve enforcement, duplicate detection, backup recovery
    cry_c = (ROOT / "firmware" / "core" / "update_manager" / "crypto_verify.c").read_text()
    assert "MBEDTLS_ECP_DP_SECP256R1" in cry_c
    assert "release_pub.bak" in cry_c and "pending_pub.tmp" in cry_c
    assert "rlp_crypto_recover_key_files" in cry_c

    # 3. Web UI must never write directly to release_pub.pem and must enforce auth + CSRF
    web_c = (ROOT / "firmware" / "core" / "web_ui" / "web_server.c").read_text()
    assert "release_pub.pem" not in web_c, "Web UI must stage via pending_pub.pem, never overwrite release_pub.pem"
    assert "rlp_crypto_stage_pending_pubkey" in web_c
    assert "X-RLP-Token" in web_c and "X-RLP-CSRF" in web_c
    assert "/api/auth" in web_c and "/api/diag" in web_c
    assert "429 Too Many Requests" in web_c

    # 4. GitHub OTA must reject revoked signing keys, HTML portals, and track full txn lifecycle
    gh_c = (ROOT / "firmware" / "core" / "github_manager" / "github_manager.c").read_text()
    assert "RLP_SIG_REVOKED_KEY" in gh_c
    assert "rlp_txn_begin" in gh_c and "RLP_TXN_PENDING_VERIFY" in gh_c
    assert "RLP_TXN_HASH_VERIFIED" in gh_c and "RLP_TXN_SIGNATURE_VERIFIED" in gh_c
    assert "bad_content_type" in gh_c

    # 5. Storage protects critical files (incl. backups) and exposes SD expansion HAL
    st_c = (ROOT / "firmware" / "core" / "storage_manager" / "storage_manager.c").read_text()
    for pf in ["release_pub.pem", "release_pub.bak", "pending_pub.pem", "pending_pub.tmp",
               "config_backup.bin", "diag_last.txt"]:
        assert pf in st_c, f"Missing protected storage file: {pf}"
    assert "rlp_storage_cleanup_temp_files" in st_c
    assert "rlp_storage_ensure_sd_layout" in st_c

    # 6. The product name lives in one header only
    brand = (ROOT / "firmware" / "configs" / "rlp_brand.h").read_text()
    assert '#define RLP_BRAND_PROJECT    "overseer"' in brand
    assert "project(overseer)" in (ROOT / "CMakeLists.txt").read_text()

    # 7. Boot state distinguishes crash resets from normal power/SW restarts
    sys_c = (ROOT / "firmware" / "core" / "system_manager" / "system_manager.c").read_text()
    assert "rlp_sys_is_crash_reset" in sys_c
    assert "RLP_SYS_SAFE_MODE" in sys_c
    assert "ESP_RST_PANIC" in sys_c

    # 8. Offline Safe Mode / Recovery safety: network getters must guard NULL mutex
    net_c = (ROOT / "firmware" / "core" / "network_manager" / "network_manager.c").read_text()
    assert "if (!s_lock) {\n        memset(out, 0, sizeof(*out));" in net_c, \
        "rlp_net_get_status must guard NULL s_lock for Safe Mode/Recovery!"

    # 9. Repo isolation: the default is this repository, auto-check OFF; legacy RLPhantom24 blocked
    ver_h = (ROOT / "firmware" / "configs" / "rlp_version.h").read_text()
    assert '#define RLP_DEFAULT_REPO_NAME     "OverSeer-Launcher"' in ver_h
    # One version number only: a second one in the build files would win without a word
    main_cmake = (ROOT / "firmware" / "main" / "CMakeLists.txt").read_text()
    assert "RLP_FW_VERSION" not in main_cmake and "RLP_FW_BUILD_NUM" not in main_cmake
    project_ver = (ROOT / "CMakeLists.txt").read_text().split('set(PROJECT_VER "')[1].split('"')[0]
    assert f'#define RLP_FW_VERSION            "{project_ver}"' in ver_h
    cfg_c = (ROOT / "firmware" / "core" / "configuration_manager" / "config_logic.c").read_text()
    assert "cfg->auto_check_updates = 0;" in cfg_c
    assert "RLPhantom24" in cfg_c and "RLPhantom24" in gh_c
    # GitHub 302 release-asset signed URLs exceed 900 B (default TX buffer is 512 B)
    hs_c = (ROOT / "firmware" / "core" / "network_manager" / "http_stream.c").read_text()
    assert ".buffer_size_tx = 2048" in gh_c and ".buffer_size_tx = 2048" in hs_c, "buffer_size_tx=2048 required for GitHub 302 redirects!"

    # 10. Custom Web PIN lives strictly in isolated rlp_sec NVS (never in rlp_cfg or logs)
    cfg_h = (ROOT / "firmware" / "core" / "configuration_manager" / "config_logic.h").read_text()
    cm_c = (ROOT / "firmware" / "core" / "configuration_manager" / "configuration_manager.c").read_text()
    assert "web_pin" not in cfg_h
    assert "rlp_sec_set_web_pin" in cm_c and '"web_pin"' in cm_c
    assert "customPin" in web_c and '"webPin"' not in web_c.split("h_status", 1)[1].split("h_logs", 1)[0]

    # 11. .gitignore blocks private keys, release outputs, and env files
    gi = (ROOT / ".gitignore").read_text()
    for pat in ["keys/", "release/", "*.pem", "*.key", "*.sig", ".env"]:
        assert pat in gi, f"Missing .gitignore rule: {pat}"

    # 11. No C trigraph sequences in embedded Web UI string
    for tri in ["??=", "??/", "??'", "??(", "??)", "??!", "??<", "??>", "??-"]:
        assert tri not in web_c, f"C trigraph '{tri}' found in web_server.c"

    # 12. Fail-closed OTA: key/revocation/manifest/.sig required before network or flash, exact RLP_SIG_VERIFIED
    dl_fn = gh_c.split("static void download_task(", 1)[1].split("esp_err_t rlp_gh_start_download_install(", 1)[0]
    assert "else if (has_key)" not in dl_fn, "Optional manifest/.sig fallback must not exist"
    assert "has_manifest" not in dl_fn, "Manifest must always be required"
    assert "if (!has_key && !s_dl_no_key_ok)" in dl_fn and "if (ki.revoked)" in dl_fn
    assert "RLP_SIG_NO_PUBKEY" in dl_fn and "RLP_SIG_REVOKED_KEY" in dl_fn
    # Without a key: only after the user agreed at the board. With a key nothing but a valid signature passes
    assert "if (sig_st != RLP_SIG_VERIFIED && !unchecked)" in dl_fn
    assert "unchecked = s_dl_no_key_ok && !has_key && sig_st == RLP_SIG_NO_PUBKEY;" in dl_fn
    assert "rlp_gh_start_download_install(&rel, false)" in web_c and "rlp_gh_start_download_install(&rel, true)" not in web_c
    cfg_ui = (ROOT / "firmware" / "ui" / "ui_cfg.c").read_text()
    assert cfg_ui.count("rlp_gh_start_download_install(&g_ui_rel, true)") == 1
    no_key_fn = cfg_ui.split("static void on_upd_no_key(", 1)[1].split("\n}\n", 1)[0]
    assert no_key_fn.index("ui_at_board()") < no_key_fn.index("rlp_gh_start_download_install(")
    first_net = dl_fn.index("https_get_text(")
    for pre in ["if (!has_key && !s_dl_no_key_ok)", "if (ki.revoked)", "manifest_url[0] == '\\0'", "sig_url[0] == '\\0'"]:
        assert pre in dl_fn and dl_fn.index(pre) < first_net, f"Precondition missing before network: {pre}"
    start_fn = gh_c.split("esp_err_t rlp_gh_start_download_install(", 1)[1].split("void rlp_gh_cancel_download(", 1)[0]
    assert "s_status.downloading = false;" in start_fn, "Must reset s_status.downloading on xTaskCreate failure"

    # Unsigned manifest version must match the version embedded in the signed image before the slot flips
    upd_c = (ROOT / "firmware" / "core" / "update_manager" / "update_manager.c").read_text()
    commit_fn = upd_c.split("esp_err_t rlp_update_stage_commit(", 1)[1].split("void rlp_update_stage_abort(", 1)[0]
    assert commit_fn.index("strncmp(desc.version, want") < commit_fn.index("esp_ota_set_boot_partition("), \
        "Signed image version must be checked before switching boot slot"

    # 13. Web endpoint auth & reduced public /api/status
    for fn in ["h_wifi", "h_gh_rels", "h_files", "h_logs", "h_diag"]:
        body = web_c.split(f"static esp_err_t {fn}(", 1)[1].split("\nstatic esp_err_t ", 1)[0]
        assert "if (!require_auth(req, false)) return ESP_OK;" in body, f"{fn} missing require_auth(req, false)"
    status_fn = web_c.split("static esp_err_t h_status(", 1)[1].split("\nstatic esp_err_t ", 1)[0]
    assert "find_valid_session(req, false)" in status_fn
    locked_part, unlocked_part = status_fn.split("if (!unlocked)", 1)
    for pub_k in ['"authRequired"', '"locked"', '"version"', '"theme"']:
        assert pub_k in locked_part, f"Public status missing {pub_k}"
    for priv_k in ['"heap"', '"spiffs"', '"ssid"', '"repo"', '"keyId"', "rlp_diag_refresh_metrics"]:
        assert priv_k not in locked_part, f"Public status leaks {priv_k}"
    assert "rlp_diag_refresh_metrics" in unlocked_part and '"heap"' in unlocked_part

    # 14. Embedded JS: no untrusted inline onclick handlers in loadWf/loadFiles or anywhere in HTML/JS
    import gzip
    import build_web_page
    html_part = build_web_page.read_page().decode("ascii")
    page_h = build_web_page.HEADER.read_text(encoding="ascii")
    packed = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})", page_h))
    assert gzip.decompress(packed).decode("ascii") == html_part, "web_page.h is old: run scripts/build_web_page.py"
    assert build_web_page.csp(html_part.encode("ascii")) in page_h
    assert build_web_page.APP_HEADER.read_text(encoding="ascii") == build_web_page.app_table(), "app_info_table.h is old: run scripts/build_web_page.py"
    import build_loader
    assert build_loader.source_hash() in build_loader.HEADER.read_text(encoding="ascii"), \
        "loader_image.h is old: run scripts/build_loader.py"
    import build_monitor
    assert build_monitor.source_hash() in build_monitor.HEADER.read_text(encoding="ascii"), \
        "monitor_image.h is old: run scripts/build_monitor.py"
    import build_app_net
    assert build_app_net.source_hash() in build_app_net.HEADER.read_text(encoding="ascii"), \
        "net_image.h is old: run scripts/build_app_net.py"
    import build_parts
    parts_table = build_parts.build()[1]
    assert build_parts.TABLE.read_text(encoding="ascii") == parts_table, "parts_table.h is old: run scripts/build_parts.py"
    # Launchers up to 2.5.0 take every .bin with one of these words in its name for a launcher
    assert not re.search("overseer|core", build_parts.file_name(parts_table)), "Another name for the file of the SD card"
    assert build_web_page.VIEWER.read_bytes().replace(b"\r\n", b"\n") == build_web_page.read_viewer(), \
        "tools/app_screen.html is old: run scripts/build_web_page.py"
    assert "RLP_WEB_PAGE_CSP" in web_c and ' onclick=' not in html_part
    for bad in ["innerHTML", "outerHTML", "insertAdjacentHTML", "document.write", "eval("]:
        assert bad not in html_part, f"{bad} in Web UI: names must go through textContent"
    assert "textContent" in html_part and "dataset." in html_part
    for m in re.finditer(r'onclick=\\?"([^"\\]*(?:\\.[^"\\]*)*)\\?"|onclick=\'([^\']*)\'', html_part):
        val = m.group(1) or m.group(2) or ""
        assert "esc(" not in val, f"Untrusted value in inline onclick: {val}"

    # 15. Pure boot logic module, zero ESP-IDF includes, wired into sys/diag/main/CMake
    boot_h = (ROOT / "firmware" / "core" / "system_manager" / "boot_logic.h").read_text()
    boot_c = (ROOT / "firmware" / "core" / "system_manager" / "boot_logic.c").read_text()
    for name, src in [("boot_logic.h", boot_h), ("boot_logic.c", boot_c)]:
        for forbidden in ["esp_", "freertos/", "nvs.h"]:
            assert forbidden not in src, f"ESP-IDF dependency '{forbidden}' found in {name}"
    cmake_txt = (ROOT / "firmware" / "main" / "CMakeLists.txt").read_text()
    assert "../core/system_manager/boot_logic.c" in cmake_txt
    assert "rlp_boot_apply_load_outcome" in sys_c
    assert "rlp_boot_should_enter_recovery" in sys_c
    assert "rlp_boot_should_enter_safe_mode" in sys_c
    diag_c = (ROOT / "firmware" / "core" / "diagnostics_manager" / "diagnostics_manager.c").read_text()
    assert "rlp_boot_gate_eval" in diag_c
    main_c = (ROOT / "firmware" / "main" / "main.c").read_text()
    assert "rlp_boot_choose_mode" in main_c

    # 16. OTA txn recovery preserves PENDING_VERIFY when INSTALLING already switched slot
    txn_c = (ROOT / "firmware" / "core" / "update_manager" / "ota_txn_logic.c").read_text()
    assert "txn->state == RLP_TXN_INSTALLING && is_pending_verify" in txn_c
    assert "txn->state = RLP_TXN_PENDING_VERIFY;" in txn_c

    # 17. Fault-injection drill envs & release refusal guard
    pio_ini = (ROOT / "platformio.ini").read_text()
    assert "default_envs = cyd_2432s024r_phase1" in pio_ini
    assert "[env:cyd_drill_fail_gate]" in pio_ini and "-DRLP_DRILL_FAIL_GATE=1" in pio_ini
    assert "[env:cyd_drill_crash]" in pio_ini and "-DRLP_DRILL_CRASH=1" in pio_ini
    assert "#ifdef RLP_DRILL_FAIL_GATE" in main_c and "Drill: forced gate fail" in main_c
    assert "#ifdef RLP_DRILL_CRASH" in main_c and "abort();" in main_c
    assert "RLP_DRILL_BUILD" in main_c and "DRILL BUILD" in main_c
    rel_py = (ROOT / "scripts" / "release.py").read_text()
    assert "RLP_DRILL_BUILD" in rel_py

    # 18. HTTPS Web UI, no plain-HTTP API server, no serial PIN leak, physical-only wipe, RAM Wi-Fi storage
    assert "httpd_ssl_start(&s_srv" in web_c and "httpd_ssl_stop(s_srv)" in web_c
    assert "httpd_start(&s_srv" not in web_c, "API server must use httpd_ssl_start, never plain httpd_start"
    assert "HTTPD_SSL_TRANSPORT_SECURE" in web_c and "cfg.session_tickets = false;" in web_c
    assert "X-Frame-Options" in web_c and "Referrer-Policy" in web_c
    assert "rlp_sys_wipe_device" not in web_c and "wipe_device" not in web_c.lower(), \
        "Device wipe must never be reachable from web_server.c"
    # Self-destruct: the web page needs a session, the code, and a switch that only the screen can set
    dead_c = (ROOT / "firmware" / "core" / "system_manager" / "destruct.c").read_text()
    dead_h = web_c.split("static esp_err_t h_destruct(", 1)[1].split("\n}\n", 1)[0]
    # The only request a locked board still takes, so it checks the session itself
    assert dead_h.index("require_session(req, true)") < dead_h.index("read_body(")
    assert len(re.findall(r"require_session\(req, ", web_c)) == 2
    gate = web_c[web_c.index("static bool require_auth("):]
    assert "rlp_destruct_is_locked()" in gate[:gate.index("\n}\n")]
    for name in ("h_screen", "h_input"):
        body = web_c[web_c.index(f"static esp_err_t {name}("):]
        assert body.index("require_auth(req") < body.index("RLP_PREF_LIVE")
    # OverSeer Link has its own copy of the picture code: both must stay the same
    link = ROOT / "link" / "OverSeerLink" / "src"
    own = (ROOT / "firmware" / "core" / "web_ui" / "live_logic.c").read_text()
    assert (link / "live_logic.c").read_text() == own.replace('"web_ui/live_logic.h"', '"live_logic.h"')
    assert "rlp_destruct_fire(code, true)" in dead_h
    # Without a code the web page can only check in, and only after this sign-in had the right one
    assert "code[0] == '\\0' && me && me->owner ? rlp_destruct_check_in_known() : rlp_destruct_check_in_web(code)" in dead_h
    assert web_c.count("rlp_destruct_check_in_known") == 1 and "rlp_destruct_check_in(" not in web_c
    assert "rlp_destruct_unlock(code, false)" in dead_h, "The web page must not open the screen's settings"
    for name in ("rlp_destruct_fire(", "rlp_destruct_clear(", "rlp_destruct_unlock("):
        own = dead_c.split("esp_err_t " + name, 1)[1].split("\n}\n", 1)[0]
        assert "check(code)" in own and "check_owner(" not in own, f"{name} always needs the code"
    assert "rlp_sys_self_destruct" not in web_c, "Only the UI task may start the wipe"
    for name in ("rlp_destruct_config", "rlp_destruct_set_code", "rlp_destruct_clear"):
        assert name not in web_c, f"{name} is for the screen only"
    assert "from_web && !s_st.remote ? ESP_ERR_NOT_ALLOWED" in dead_c
    fire_check = dead_c.split("static esp_err_t check(", 1)[1].split("\n}\n", 1)[0]
    assert fire_check.index("s_st.bad++") < fire_check.index("save()") < fire_check.index("derive("), \
        "A try must be stored before the code is checked"
    # Display fixes never touch signed apps or the launcher
    inst_c = (ROOT / "firmware" / "core" / "app_manager" / "app_install.c").read_text()
    assert "off == 0U && !c->has_sig && !c->is_launcher" in inst_c
    # The RESET setting is at the same place in the launcher and in the bootloader
    boot_c = (ROOT / "bootloader_components" / "launcher_return" / "launcher_return.c").read_text()
    upd_c = (ROOT / "firmware" / "core" / "update_manager" / "update_manager.c").read_text()
    assert "STAY_ADDR      0xD000U" in boot_c and "MARK_PART_OFF 0xD000U" in upd_c
    assert boot_c.count("0x59415453U") == 1 and upd_c.count("0x59415453U") == 1
    assert "rlp_web_get_admin_pin()" not in main_c, "Admin PIN must never be printed on serial"
    assert "WebAdminPIN=%s" not in main_c, "Admin PIN must never be printed on serial"
    assert "esp_wifi_set_storage(WIFI_STORAGE_RAM)" in net_c, "Wi-Fi driver must use WIFI_STORAGE_RAM"
    assert "cfg.nvs_enable = 0;" in net_c, "Wi-Fi driver must not use NVS"
    assert "nvs.net80211" in net_c, "Legacy nvs.net80211 credentials must be erased on boot"
    assert net_c.index("nvs.net80211") < net_c.index("esp_wifi_init(&cfg)"), \
        "Legacy nvs.net80211 erase must happen before esp_wifi_init"
    assert "esp_wifi_init(&cfg)" in net_c and \
        net_c.index("esp_wifi_init(&cfg)") < net_c.index("esp_wifi_set_storage(WIFI_STORAGE_RAM)"), \
        "esp_wifi_set_storage(WIFI_STORAGE_RAM) must run right after esp_wifi_init"
    assert "rlp_cfg_save_scrubbed();" in web_c, "Forget must also replace the previous config copy"
    assert "rlp_sys_wipe_device" in sys_c
    wipe_fn = sys_c.split("static esp_err_t wipe(", 1)[1]
    assert "otadata" not in wipe_fn and "ota_0" not in wipe_fn and "phy_init" not in wipe_fn, \
        "Wipe must not touch otadata, the launcher slot, or phy_init"
    assert "esp_ota_get_running_partition() != rlp_space_region()" in wipe_fn, "Wipe must not erase the running app"
    assert wipe_fn.index("rlp_space_reset()") < wipe_fn.index("nvs_flash_deinit()")
    for p_label in ['"nvs"', '"seerfs"']:
        assert p_label in wipe_fn, f"Wipe missing target partition {p_label}"

    # 19. SD Firmware & Slot Manager invariants
    sd_fw_c = (ROOT / "firmware" / "core" / "storage_manager" / "sd_firmware.c").read_text()
    sd_logic_h = (ROOT / "firmware" / "core" / "storage_manager" / "sd_firmware_logic.h").read_text()
    sd_logic_c = (ROOT / "firmware" / "core" / "storage_manager" / "sd_firmware_logic.c").read_text()
    for name, src in [("sd_firmware_logic.h", sd_logic_h), ("sd_firmware_logic.c", sd_logic_c)]:
        for forbidden in ["esp_", "freertos/", "nvs.h"]:
            assert forbidden not in src, f"ESP-IDF dependency '{forbidden}' found in {name}"
    inst_c = (ROOT / "firmware" / "core" / "app_manager" / "app_install.c").read_text()
    assert "esp_ota_set_boot_partition" not in inst_c + sd_fw_c, "Installing must never change the boot slot"
    assert "rlp_update_stage_commit" not in inst_c, "Installs must use finish_no_switch, not stage_commit"
    assert "rlp_update_invalidate_alt_slot" in inst_c, "A refused install must invalidate the slot"
    inst_fn = inst_c.split("static bool cb_done(", 1)[1].split("static const rlp_str_cbs_t kStreamCbs", 1)[0]
    for a, b in [("read_back(", "rlp_crypto_verify_ecdsa("),
                 ("rlp_crypto_verify_ecdsa(", "rlp_sd_fw_decide_install("),
                 ("rlp_sd_fw_decide_install(", "erase_data_rest("),
                 ("erase_data_rest(", "rlp_space_apply("),
                 ("rlp_space_apply(", "rlp_update_stage_finish_no_switch("),
                 ("rlp_space_apply(", "rlp_wide_finish("),
                 ("rlp_wide_finish(", "rlp_update_stage_finish_wide(")]:
        assert inst_fn.index(a) < inst_fn.index(b), f"Install order: {a} must come before {b}"
    hdr_fn = inst_c.split("static bool cb_header(", 1)[1].split("static bool cb_write_app(", 1)[0]
    assert hdr_fn.index("rlp_inst_save_old_data()") < hdr_fn.index("rlp_update_stage_begin("), \
        "Old app data must be saved before its space is reused"
    assert "Launcher update needs signature" in hdr_fn, "Unsigned launchers must be refused"
    for entry in ["esp_err_t rlp_inst_start_listed(", "esp_err_t rlp_inst_push_begin("]:
        assert "rlp_sec_get_allow_unsigned_apps()" in inst_c.split(entry, 1)[1].split("\n}\n", 1)[0]
    assert 'strncmp(url, "https://", 8) != 0' in inst_c, "Installs from an address must use HTTPS"
    assert "esp_crt_bundle_attach" in hs_c and "Insecure redirect refused" in hs_c
    assert "rlp_sec_get_allow_unsigned_apps" in cm_c and "return (err == ESP_OK && v == 1U);" in cm_c, \
        "Unsigned apps must default OFF"
    assert "rlp_sec_clear_allow_unsigned_apps();" in cm_c.split("esp_err_t rlp_cfg_reset_defaults(", 1)[1].split("esp_err_t rlp_cfg_backup_to_storage(", 1)[0], \
        "Defaults must turn unsigned apps OFF"
    assert "rlp_sec_set_allow_unsigned_apps" not in web_c, "web_server.c must not change unsigned apps setting"
    for fn in ["h_fs_put", "h_fs_save", "h_fs_op", "h_app_push", "h_app_url", "h_app_action", "h_nvs_post"]:
        body = web_c.split(f"static esp_err_t {fn}(", 1)[1]
        assert body.lstrip("httpd_req_t *) {\n").startswith("if (!require_auth(req, true)) return ESP_OK;"), \
            f"{fn} must check session and CSRF first"
    for fn in ["h_fs_list", "h_fs_index", "h_fs_get", "h_app_status", "h_nvs_get"]:
        assert "if (!require_auth(req, false)) return ESP_OK;" in web_c.split(f"static esp_err_t {fn}(", 1)[1][:120]
    assert 'strncmp(ns, "rlp_", 4) == 0' in web_c and 'strncmp(ns, "seer_", 5) == 0' in web_c, \
        "The settings editor must not reach the launcher's own keys"
    assert "allowUnsigned" in unlocked_part and "allowUnsigned" not in locked_part
    assert '"sdInstall"' in unlocked_part and '"sdInstall"' not in locked_part
    assert "rlp_update_claim_op(RLP_FLASH_OP_SD_INSTALL)" in inst_c
    assert "rlp_update_claim_op(RLP_FLASH_OP_GH_OTA)" in gh_c
    assert "rlp_update_claim_op(RLP_FLASH_OP_WIPE)" in sys_c
    upd_c = (ROOT / "firmware" / "core" / "update_manager" / "update_manager.c").read_text()
    commit_fn = upd_c.split("esp_err_t rlp_update_stage_commit(", 1)[1]
    assert commit_fn.index("set_stage_dirty(0)") < commit_fn.index("return esp_ota_set_boot_partition(")
    assert upd_c.index("set_stage_dirty(alt->address)") < upd_c.index("esp_ota_begin(alt"), \
        "A slot must be marked unchecked before it is written"
    assert "!s_status.alt_img_valid || !rlp_update_is_launcher_name(s_status.alt_name)" in upd_c, "Rollback must not start another app"
    sdk_def = (ROOT / "firmware" / "configs" / "sdkconfig.defaults").read_text()
    assert "CONFIG_FATFS_LFN_HEAP=y" in sdk_def and "CONFIG_FATFS_MAX_LFN=96" in sdk_def
    assert "CONFIG_BOOTLOADER_PROJECT_VER=5" in sdk_def, "Bootloader version 5 required: return hook, table repair, crash guard, RESET setting"

    # 20. Apps launcher invariants: app_offset/app_size, bootloader return guard, safe otadata hook
    assert "esp_ota_get_bootloader_description(" in upd_c, "update_manager must read bootloader version"
    start_slot_fn = upd_c.split("esp_err_t rlp_update_start_other_slot(", 1)[1].split("esp_err_t rlp_update_stage_begin(", 1)[0]
    assert "!s_status.return_supported" in start_slot_fn and "ESP_ERR_NOT_SUPPORTED" in start_slot_fn, \
        "Start must be blocked without bootloader return support"
    hook_c = (ROOT / "bootloader_components" / "launcher_return" / "launcher_return.c").read_text()
    assert "active ^ 1" in hook_c, "Bootloader hook must write only the unused otadata sector"
    assert hook_c.count("bootloader_flash_erase_sector(") == 2, "Bootloader may erase only the table and one otadata sector"
    assert hook_c.count("bootloader_flash_write(") == 3, "Bootloader may write only the table and one otadata sector"
    assert "bootloader_flash_erase_sector(ESP_PARTITION_TABLE_OFFSET / FLASH_SECTOR_SIZE)" in hook_c
    assert "table_has_checksum()" in hook_c, "A table without its checksum entry must be repaired"
    assert "bs.ota_info.offset / FLASH_SECTOR_SIZE + (uint32_t)(active ^ 1)" in hook_c

    # 21. Home layout, move-home, and SD launcher backup invariants
    bkp_logic_h = (ROOT / "firmware" / "core" / "storage_manager" / "launcher_backup_logic.h").read_text()
    bkp_logic_c = (ROOT / "firmware" / "core" / "storage_manager" / "launcher_backup_logic.c").read_text()
    for name, src in [("launcher_backup_logic.h", bkp_logic_h), ("launcher_backup_logic.c", bkp_logic_c)]:
        for forbidden in ["esp_", "freertos/", "nvs.h"]:
            assert forbidden not in src, f"ESP-IDF dependency '{forbidden}' found in {name}"
    assert "if (pending_verify)" in bkp_logic_c and "RLP_MOVE_HOME_WAIT_HEALTHY" in bkp_logic_c
    mh_fn = upd_c.split("esp_err_t rlp_update_move_home(", 1)[1].split("static esp_err_t switch_to_other_slot_and_reboot(", 1)[0]
    assert "RLP_FLASH_OP_MOVE_HOME" in mh_fn
    assert "ESP_OTA_IMG_PENDING_VERIFY" in mh_fn and "rlp_move_home_decide(" in mh_fn
    assert mh_fn.index("memcmp(sha_src, sha_dst") < mh_fn.index("esp_ota_set_boot_partition("), \
        "Move home must set boot partition only after SHA-256 compare"
    bkp_c = (ROOT / "firmware" / "core" / "storage_manager" / "launcher_backup.c").read_text()
    rest_fn = bkp_c.split("static void restore_task(", 1)[1].split("void rlp_launcher_bkp_init(", 1)[0]
    assert rest_fn.index("rlp_update_stage_read(") < rest_fn.index("memcmp(ctx->digest, ctx->rec.sha256")
    assert rest_fn.index("memcmp(ctx->digest, ctx->rec.sha256") < rest_fn.index("rlp_update_stage_commit("), \
        "Backup restore must compare flash read-back SHA-256 with NVS record before commit"
    prune_fn = bkp_c.split("static void prune_old_backups(", 1)[1].split("static void forget_record(", 1)[0]
    assert "before->entries[i].name" in prune_fn and "opendir" not in bkp_c, \
        "Only backups recorded by this board may be deleted"
    assert "ota->max_launcher_bytes" in gh_c

    # 22. Vault: no app starts without cleaning RAM, only the screen controls it, nothing secret is logged
    vault = ROOT / "firmware" / "core" / "vault"
    core_c, plain_c, board_c = ((vault / n).read_text() for n in ("vault.c", "vault_plain.c", "vault_board.c"))
    for fn in ("static esp_err_t start_wide_app(", "static esp_err_t switch_to_other_slot_and_reboot("):
        body = upd_c.split(fn, 1)[1].split("\n}\n", 1)[0]
        assert "rlp_vault_restart();" in body and "esp_restart()" not in body, fn
    assert "esp_register_shutdown_handler(clean_ram)" in board_c
    # Launchers without this text are refused while the vault is on, so each new one must have it.
    mark = re.search(r'k_mark\[\] = "([^"]+)"', (vault / "vault_extra.c").read_text()).group(1)
    assert f'kPre[] = "{mark}"' in core_c
    fw_bin = ROOT / ".pio" / "build" / "cyd_2432s024r_phase1" / "firmware.bin"
    assert not fw_bin.is_file() or mark.encode() in fw_bin.read_bytes()
    commit = upd_c.split("esp_err_t rlp_update_stage_commit(", 1)[1].split("\n}\n", 1)[0]
    assert commit.index("rlp_vault_check_launcher(") < commit.index("esp_ota_set_boot_partition(")
    for word in ("rlp_vault_job_start", "rlp_vault_unlock", "rlp_vault_turn_", "rlp_vault_change", "rlp_vault_card_delete"):
        assert word not in web_c, f"{word}: the web page must not control the vault"
    for name, src in (("vault.c", core_c), ("vault_plain.c", plain_c), ("vault_board.c", board_c)):
        for call in re.findall(r"rlp_log_event\((.*?)\);", src, re.S):
            assert not re.search(r"\b(pass|key|buf|kek|again|g->a|g->b|out|data)\b(?!\w)", re.sub(r'"[^"]*"', "", call)), f"{name}: {call}"
    for bad in ("esp_efuse", "nvs_flash_secure", "esp_flash_encrypt"):
        assert bad not in core_c + plain_c + board_c
    print("  PASS hardening invariants (ota_txn_logic, boot_logic, drill guard, fail-closed OTA, P-256/bak, HTTPS Web auth/CSRF/XSS, no serial PIN, RAM Wi-Fi, physical wipe, SD firmware/slots, home layout/move-home/SD backup, SD HAL, brand, repo, .gitignore)")


def test_no_hardcoded_secrets() -> None:
    bad = ["ghp_", "github_pat_", "BEGIN PRIVATE KEY", "BEGIN EC PRIVATE KEY"]
    for p in (ROOT / "firmware").rglob("*"):
        if p.suffix in {".c", ".h", ".defaults", ".yml"}:
            t = p.read_text(errors="ignore")
            for needle in bad:
                assert needle not in t, f"Secret pattern '{needle}' found in {p}"
    print("  PASS secret scan (no hardcoded tokens/keys)")


def test_no_non_ascii_string_literals() -> None:
    """Compiled firmware string literals must be ASCII-only for stock LVGL Montserrat fonts."""
    for p in (ROOT / "firmware").rglob("*"):
        if p.suffix not in {".c", ".h"}:
            continue
        rel = p.relative_to(ROOT / "firmware").as_posix()
        if rel == "core/web_ui/web_server.c":
            continue
        src = p.read_text(encoding="utf-8")
        i = 0
        n = len(src)
        line = 1
        while i < n:
            ch = src[i]
            if ch == "\n":
                line += 1
                i += 1
            elif ch == "/" and i + 1 < n and src[i + 1] == "/":
                i += 2
                while i < n and src[i] != "\n":
                    i += 1
            elif ch == "/" and i + 1 < n and src[i + 1] == "*":
                i += 2
                while i + 1 < n and not (src[i] == "*" and src[i + 1] == "/"):
                    if src[i] == "\n":
                        line += 1
                    i += 1
                i += 2
            elif ch == "'":
                i += 1
                while i < n and src[i] != "'":
                    if src[i] == "\\" and i + 1 < n:
                        i += 2
                    else:
                        if src[i] == "\n":
                            line += 1
                        i += 1
                i += 1
            elif ch == '"':
                start_line = line
                i += 1
                while i < n and src[i] != '"':
                    if src[i] == "\\" and i + 1 < n:
                        i += 2
                    else:
                        if src[i] == "\n":
                            line += 1
                        assert ord(src[i]) <= 0x7F, (
                            f"Non-ASCII char U+{ord(src[i]):04X} in string literal at "
                            f"firmware/{rel}:{start_line}"
                        )
                        i += 1
                i += 1
            else:
                i += 1
    print("  PASS ASCII string literal scan (no non-ASCII in compiled firmware strings)")


def test_small_printf() -> None:
    """The small printf (CONFIG_NEWLIB_NANO_FORMAT) prints rubbish for these formats."""
    bad = re.compile(r"PRI[diouxX]64|%[-+ #0]*[\d*]*(?:\.[\d*]+)?(?:ll|hh|z|j|t)[diouxX]")
    decimal = re.compile(r"(?<!%)%[-+ #0]*[\d*]*(?:\.[\d*]+)?l?[aefgAEFG]|\b(?:strtof|strtold|atof)\(")
    for base in ("core", "ui", "drivers", "main"):
        for path in (ROOT / "firmware" / base).rglob("*.c"):
            for no, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
                assert not bad.search(line), f"{path.relative_to(ROOT)}:{no}: format the small printf does not know"
                assert path.name == "small_numbers.c" or not decimal.search(line), f"{path.relative_to(ROOT)}:{no}: small_numbers.c has no decimals"
    print("  PASS printf formats (no 64-bit, size_t or char lengths, no decimals)")


def test_boards() -> None:
    """One firmware per chip, and its partition table is the one the bootloader restores."""
    ini = (ROOT / "platformio.ini").read_text()
    for f in (ROOT / "firmware" / "configs" / "boards").glob("*.defaults"):
        assert f"[env:{f.stem}]" in ini and f"boards/{f.name}" in ini, f"{f.stem} is not in platformio.ini"
    # The rules themselves: tests/test_boards.c
    ids = re.findall(r'\.id = "([^"]+)"', (ROOT / "hardware" / "boards.c").read_text())
    assert len(ids) == len(set(ids)) >= 10 and all(len(i) < 24 for i in ids), ids
    assert ids[0] == "ESP32-2432S024R", "The settings of released launchers mean the first line"
    known = (ROOT / "hardware" / "board.h").read_text()
    assert f'RLP_HW_COMPAT_ID          "{ids[0]}"' in known, "Released launchers accept updates only for this name"
    # What depends on the board is known only at run time
    for path in (ROOT / "firmware").rglob("*.[ch]"):
        for no, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            assert not (line.startswith(("#if", "#elif")) and re.search(r"RLP_(PANEL|TOUCH|LCD|BOARD)_", line)), \
                f"{path.relative_to(ROOT)}:{no}: the board is not known when this is built"
    boot = (ROOT / "bootloader_components" / "launcher_return" / "launcher_return.c").read_text()
    space = (ROOT / "firmware" / "core" / "app_manager" / "app_space_logic.h").read_text()
    for mb, size in ((4, 0x290000), (16, 0xE90000)):
        csv = (ROOT / "partitions" / f"partitions_overseer_{mb}mb.csv").read_text()
        assert re.search(rf"^ota_1,.*0x170000,\s*0x{size:X},", csv, re.M), csv
        assert 0x170000 + size == mb * 0x100000
        assert f"APP_SPACE_SIZE 0x{size:X}" in boot and f"0x{size:X}U" in space
    print(f"  PASS boards ({len(ids)})")


def test_fonts() -> None:
    sys.path.insert(0, str(ROOT / "scripts"))
    import build_fonts
    known = set(build_fonts.SYMBOLS)
    used = set()
    for f in (ROOT / "firmware").rglob("*.[ch]"):
        used |= set(re.findall(r"\bLV_SYMBOL_([A-Z_0-9]+)", f.read_text(encoding="utf-8")))
    assert used <= known | {"BULLET"}, f"Not in build_fonts.py: {used - known}"
    ui_text = (ROOT / "firmware" / "ui" / "ui_text.c").read_text(encoding="utf-8")
    table = re.search(r"k_lv_symbol_cps\[\][^{]*\{(.*?)\};", ui_text, re.S)[1]
    assert {int(n, 16) for n in re.findall(r"0x[0-9A-Fa-f]+", table)} == set(build_fonts.SYMBOLS.values()), \
        "k_lv_symbol_cps and build_fonts.py differ"
    if not build_fonts.LVGL.is_dir():
        print("  PASS symbols; SKIP fonts (LVGL not downloaded yet)")
        return
    for name, text in build_fonts.build().items():
        assert (build_fonts.OUT / name).read_text(encoding="utf-8") == text, f"{name} is old: run scripts/build_fonts.py"
    print(f"  PASS fonts ({len(known)} symbols)")


def main() -> None:
    print("=== OverSeer Automated Verification ===")
    sizes = test_partitions()
    test_sdkconfig()
    test_binary(sizes)
    test_manifest_and_signature_rejection()
    test_hardening_invariants()
    test_no_hardcoded_secrets()
    test_no_non_ascii_string_literals()
    test_small_printf()
    test_boards()
    test_fonts()
    print("ALL AUTOMATED CHECKS PASSED!")


if __name__ == "__main__":
    main()
