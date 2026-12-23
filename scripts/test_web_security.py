#!/usr/bin/env python3
"""Live LAN security test suite for OverSeer HTTPS PIN-protected Web UI."""

import argparse
import hashlib
import http.client
import json
import ssl
import sys
import urllib.parse


def normalize_cert_fp(value: str) -> str:
    """Normalize a hex SHA-256 cert fingerprint (colons/spaces/case optional, >=8 bytes)."""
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
    want = normalize_cert_fp(expected_fp)
    actual = hashlib.sha256(der_bytes).hexdigest()
    return actual.startswith(want), actual


def _make_tls_context() -> ssl.SSLContext:
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    return ctx


class _PinnedHTTPSConnection(http.client.HTTPSConnection):
    def __init__(self, host: str, port: int = 443, timeout: float = 8.0,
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


def req_with_headers(base: str, path: str, method: str = "GET", body=None,
                     headers: dict | None = None, content_type: str = "application/json",
                     cert_fp: str | None = None) -> tuple[int, dict[str, str], str]:
    parsed = urllib.parse.urlparse(base)
    host = parsed.hostname or base
    port = parsed.port or (443 if parsed.scheme == "https" else 80)
    hdrs = dict(headers or {})
    data = None
    if body is not None:
        if isinstance(body, (dict, list)):
            data = json.dumps(body).encode("utf-8")
            hdrs.setdefault("Content-Type", content_type)
        elif isinstance(body, str):
            data = body.encode("utf-8")
            hdrs.setdefault("Content-Type", content_type)
        else:
            data = body
    if parsed.scheme == "https":
        conn: http.client.HTTPConnection = _PinnedHTTPSConnection(
            host, port=port, timeout=8.0, context=_make_tls_context(), expected_fp=cert_fp
        )
    else:
        conn = http.client.HTTPConnection(host, port=port, timeout=8.0)
    try:
        conn.request(method, path, body=data, headers=hdrs)
        resp = conn.getresponse()
        resp_hdrs = {k.lower(): v for k, v in resp.getheaders()}
        return resp.status, resp_hdrs, resp.read().decode("utf-8", "replace")
    finally:
        conn.close()


def req(base: str, path: str, method: str = "GET", body=None,
        headers: dict | None = None, content_type: str = "application/json",
        cert_fp: str | None = None) -> tuple[int, str]:
    code, _, text = req_with_headers(
        base, path, method, body, headers, content_type, cert_fp=cert_fp
    )
    return code, text


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--ip", required=True, help="Device IPv4 address (e.g. 192.168.4.1)")
    ap.add_argument("--pin", required=True, help="6-digit WebAdminPIN from LCD (CONNECT/SETTINGS)")
    ap.add_argument("--cert-fp", help="Expected TLS cert SHA-256 or >=8-byte LCD prefix (colons optional)")
    ap.add_argument("--stage-test-key", action="store_true",
                    help="Stage a throwaway ECDSA P-256 pubkey to pending_pub.pem for LCD Approve/Reject test")
    args = ap.parse_args()

    cert_fp = None
    if args.cert_fp:
        cert_fp = normalize_cert_fp(args.cert_fp)
        print(f"Pinning TLS certificate SHA-256 prefix: {cert_fp.upper()}")
    else:
        print(
            "WARNING: --cert-fp not provided; accepting self-signed TLS certificate without "
            "verifying device identity. Compare with LCD CONNECT screen before trusting."
        )

    base = f"https://{args.ip}"
    print(f"=== OverSeer Live Web Security Tests ({base}) ===")

    # 0. Port 80 redirect server must only 301 to https://<device-ip>/ (never trust Host header)
    r_code, r_hdrs, _ = req_with_headers(
        f"http://{args.ip}", "/api/status", "GET", headers={"Host": "evil.example"}
    )
    assert r_code == 301 and r_hdrs.get("location") == f"https://{args.ip}/", \
        f"Port 80 redirect failed: {r_code} Location={r_hdrs.get('location')!r}"
    print(f"  PASS HTTP->HTTPS redirect (301 -> https://{args.ip}/, Host header ignored)")

    # 1. Public index, HTTPS notice & security headers
    code, idx_hdrs, html = req_with_headers(base, "/", cert_fp=cert_fp)
    assert code == 200 and "encrypted with https" in html.lower(), f"GET / failed: {code}"
    assert "fingerprint" in html.lower(), "Fingerprint notice missing from HTML"
    assert idx_hdrs.get("x-frame-options", "").upper() == "DENY", \
        f"Missing X-Frame-Options: DENY ({idx_hdrs.get('x-frame-options')!r})"
    assert idx_hdrs.get("referrer-policy", "").lower() == "no-referrer", \
        f"Missing Referrer-Policy: no-referrer ({idx_hdrs.get('referrer-policy')!r})"
    assert idx_hdrs.get("x-content-type-options", "").lower() == "nosniff"
    assert args.pin not in html, "Admin PIN leaked in HTML!"
    print(f"  PASS GET / (200, {len(html)} B, HTTPS notice + security headers, PIN absent)")

    # 2. Public status — reduced payload only (no internal telemetry or secrets)
    code, body = req(base, "/api/status", cert_fp=cert_fp)
    assert code == 200, f"GET /api/status failed: {code}"
    st_pub = json.loads(body)
    assert set(st_pub.keys()) == {"authRequired", "locked", "version", "theme"}, \
        f"Unexpected public /api/status keys: {sorted(st_pub.keys())}"
    assert st_pub.get("authRequired") is True and st_pub.get("locked") is True
    assert isinstance(st_pub.get("version"), str) and isinstance(st_pub.get("theme"), dict)
    assert args.pin not in body, "Admin PIN value leaked in /api/status!"
    code_inv, body_inv = req(base, "/api/status", "GET", headers={"X-RLP-Token": "0" * 32}, cert_fp=cert_fp)
    assert code_inv == 200 and json.loads(body_inv) == st_pub, \
        f"Invalid token did not receive reduced /api/status: {code_inv} {body_inv}"
    print(f"  PASS GET /api/status public & invalid-token (200, {len(body)} B, reduced keys only, locked=True)")

    # 3. Unauthorized access MUST return 401 on protected GET & POST routes
    for path, method, payload in [
        ("/api/logs", "GET", None),
        ("/api/diag", "GET", None),
        ("/api/files", "GET", None),
        ("/api/wifi", "GET", None),
        ("/api/gh/releases", "GET", None),
        ("/api/settings", "POST", {"bigMode": 0}),
        ("/api/pubkey", "POST", "-----BEGIN PUBLIC KEY-----\ninvalid\n-----END PUBLIC KEY-----"),
        ("/api/system", "POST", {"action": "backup"}),
    ]:
        c, _ = req(
            base, path, method, payload,
            content_type="text/plain" if path == "/api/pubkey" else "application/json",
            cert_fp=cert_fp,
        )
        assert c == 401, f"Expected 401 on unauth {method} {path}, got {c}"
    print("  PASS unauthorized access (401 on /api/logs, /api/diag, /api/files, /api/wifi, /api/gh/releases, /api/settings, /api/pubkey, /api/system)")

    # 4. Valid authentication with LCD PIN
    code, body = req(base, "/api/auth", "POST", {"pin": args.pin}, cert_fp=cert_fp)
    assert code == 200, f"Valid PIN auth failed: {code} {body}"
    auth = json.loads(body)
    tok, csrf, ttl = auth["token"], auth["csrf"], auth["expiresIn"]
    assert len(tok) == 32 and len(csrf) == 32 and ttl == 1800
    print(f"  PASS valid auth (200, 128-bit token+csrf, expiresIn={ttl}s)")

    # 5. Authenticated full status & sensitive GETs — verify zero secret leakage
    c_st, b_st = req(base, "/api/status", "GET", headers={"X-RLP-Token": tok}, cert_fp=cert_fp)
    assert c_st == 200, f"Authenticated GET /api/status failed: {c_st}"
    st_before = json.loads(b_st)
    assert st_before.get("authRequired") is True and st_before.get("locked") is False
    assert "bigMode" in st_before and "heap" in st_before
    for bad_key in ("pin", "pat", "password"):
        assert bad_key not in st_before and bad_key not in st_before.get("repo", {}), \
            f"Secret field '{bad_key}' exposed in /api/status!"
    assert args.pin not in b_st, "Admin PIN value leaked in authenticated /api/status!"
    c_files, b_files = req(base, "/api/files", "GET", headers={"X-RLP-Token": tok}, cert_fp=cert_fp)
    c_wifi, b_wifi = req(base, "/api/wifi", "GET", headers={"X-RLP-Token": tok}, cert_fp=cert_fp)
    c_rels, b_rels = req(base, "/api/gh/releases", "GET", headers={"X-RLP-Token": tok}, cert_fp=cert_fp)
    assert c_files == 200 and c_wifi == 200 and c_rels == 200
    assert args.pin not in b_files and args.pin not in b_wifi and args.pin not in b_rels
    c_logs, b_logs = req(base, "/api/logs", "GET", headers={"X-RLP-Token": tok}, cert_fp=cert_fp)
    assert c_logs == 200 and args.pin not in b_logs
    c_diag, b_diag = req(base, "/api/diag", "GET", headers={"X-RLP-Token": tok}, cert_fp=cert_fp)
    assert c_diag == 200 and "[BOOT]" in b_diag and "[SECURITY]" in b_diag and "[RECOVERY / TXN]" in b_diag
    assert args.pin not in b_diag
    print(f"  PASS authenticated GET /api/status (locked=False), /api/files, /api/wifi, /api/gh/releases, /api/logs & /api/diag ({len(b_diag)} B, PIN absent)")

    # 6. CSRF rejection (missing + wrong CSRF header with valid session token)
    c_nocsrf, _ = req(base, "/api/settings", "POST", {"bigMode": st_before["bigMode"]},
                      headers={"X-RLP-Token": tok}, cert_fp=cert_fp)
    c_badcsrf, _ = req(base, "/api/settings", "POST", {"bigMode": st_before["bigMode"]},
                       headers={"X-RLP-Token": tok, "X-RLP-CSRF": "0" * 32}, cert_fp=cert_fp)
    assert c_nocsrf == 401 and c_badcsrf == 401, f"CSRF fail: missing={c_nocsrf} wrong={c_badcsrf}"
    print("  PASS CSRF rejection (401 on missing and mismatched X-RLP-CSRF)")

    # 7. Protected storage file deletion, malformed JSON, oversized body & path traversal
    c_del, b_del = req(base, "/api/files/delete", "POST", {"name": "diag_last.txt"},
                       headers={"X-RLP-Token": tok, "X-RLP-CSRF": csrf}, cert_fp=cert_fp)
    assert c_del == 400 and "protected" in b_del.lower(), f"Expected protected reject, got {c_del} {b_del}"
    c_trav, _ = req(base, "/api/files/delete", "POST", {"name": "../nvs"},
                    headers={"X-RLP-Token": tok, "X-RLP-CSRF": csrf}, cert_fp=cert_fp)
    assert c_trav == 400, f"Path traversal not rejected: {c_trav}"
    c_badj, _ = req(base, "/api/settings", "POST", "{bad-json",
                    headers={"X-RLP-Token": tok, "X-RLP-CSRF": csrf}, cert_fp=cert_fp)
    assert c_badj == 400, f"Malformed JSON not rejected: {c_badj}"
    c_big, _ = req(base, "/api/settings", "POST", "{" + "a" * 1500 + "}",
                   headers={"X-RLP-Token": tok, "X-RLP-CSRF": csrf}, cert_fp=cert_fp)
    assert c_big == 400, f"Oversized body not rejected: {c_big}"
    c_auto, _ = req(base, "/api/settings", "POST", {"repoOwner": "example", "repoName": "RLPhantom24", "autoCheck": 1},
                    headers={"X-RLP-Token": tok, "X-RLP-CSRF": csrf}, cert_fp=cert_fp)
    assert c_auto == 400, f"Blocked RLPhantom24 autoCheck not rejected: {c_auto}"
    print("  PASS protected delete, path traversal, malformed JSON, oversized body & repo block (400)")

    # 8. Optional: Two-step public-key staging (never overwrites active key!)
    if args.stage_test_key:
        from cryptography.hazmat.primitives import serialization
        from cryptography.hazmat.primitives.asymmetric import ec

        priv = ec.generate_private_key(ec.SECP256R1())
        pub_pem = priv.public_key().public_bytes(
            serialization.Encoding.PEM,
            serialization.PublicFormat.SubjectPublicKeyInfo,
        )
        expected_fp = hashlib.sha256(pub_pem).hexdigest()[:16]
        c_pk, b_pk = req(base, "/api/pubkey", "POST", pub_pem,
                         headers={"X-RLP-Token": tok, "X-RLP-CSRF": csrf},
                         content_type="text/plain", cert_fp=cert_fp)
        assert c_pk == 200, f"Pubkey stage failed: {c_pk} {b_pk}"
        j_pk = json.loads(b_pk)
        assert j_pk.get("fingerprint") == expected_fp
        _, b_after = req(base, "/api/status", "GET", headers={"X-RLP-Token": tok}, cert_fp=cert_fp)
        st_after = json.loads(b_after)
        assert st_after.get("keyId") == st_before.get("keyId"), "Active key changed without physical approval!"
        assert st_after.get("keyPending") is True and st_after.get("keyPendingFp") == expected_fp
        print(f"  PASS pubkey staging (200, FP={expected_fp}, active key unchanged - approve/reject on LCD -> HARDWARE)")

    # 9. Logout invalidates session immediately
    c_lo, _ = req(base, "/api/logout", "POST", {}, headers={"X-RLP-Token": tok, "X-RLP-CSRF": csrf}, cert_fp=cert_fp)
    assert c_lo == 200
    c_post_lo, _ = req(base, "/api/diag", "GET", headers={"X-RLP-Token": tok}, cert_fp=cert_fp)
    assert c_post_lo == 401, f"Token still worked after logout: {c_post_lo}"
    print("  PASS logout invalidation (200 -> 401; 1800s TTL expiry verified in code, not waited live)")

    # 10. Rate limiting (5 wrong PINs within 60s -> HTTP 429) — run last!
    codes = []
    for _ in range(6):
        c_bad, _ = req(base, "/api/auth", "POST", {"pin": "000000" if args.pin != "000000" else "999999"}, cert_fp=cert_fp)
        codes.append(c_bad)
    assert codes[:4] == [401, 401, 401, 401] and codes[4] == 429 and codes[5] == 429, f"Unexpected rate-limit codes: {codes}"
    print(f"  PASS rate limiting ({codes} - locked 60s after 5th bad PIN)")
    print("ALL LIVE WEB SECURITY TESTS PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
