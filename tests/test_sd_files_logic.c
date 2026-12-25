#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "app_manager/sd_files_logic.h"

int main(void) {
    assert(rlp_fml_path_ok("/sdcard"));
    assert(!rlp_fml_name_ok("\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF.\xFF\xFF\xFF") && rlp_fml_name_ok("\xFF" "a"));
    assert(rlp_fml_path_ok("/sdcard/firmware"));
    assert(rlp_fml_path_ok("/sdcard/a/b/c.bin"));
    assert(rlp_fml_path_ok("/sdcard/.hidden"));

    const char *bad[] = {
        NULL, "", "/", "/storage/a", "/sdcard2/a", "/sdcard/",
        "/sdcard/..", "/sdcard/../etc", "/sdcard/a/..", "/sdcard/a/../b",
        "/sdcard/a/./b", "/sdcard/.", "/sdcard/a//b", "/sdcard/a\\b",
        "/sdcard/a..b", "/sdcard/a:b", "/sdcard/a*b", "/sdcard/a?b",
        "/sdcard/a\nb", "/sdcard/a\x7f" "b",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        assert(!rlp_fml_path_ok(bad[i]));
    }

    char longp[RLP_FML_PATH_MAX + 5U];
    memset(longp, 'a', sizeof(longp) - 1U);
    memcpy(longp, "/sdcard/", 8U);
    longp[sizeof(longp) - 1U] = '\0';
    assert(!rlp_fml_path_ok(longp));

    char out[220];
    assert(rlp_fml_join("/sdcard", "firmware", out, sizeof(out)));
    assert(strcmp(out, "/sdcard/firmware") == 0);
    assert(!rlp_fml_join("/sdcard", "../x", out, sizeof(out)));
    assert(!rlp_fml_join("/sdcard", "a/b", out, sizeof(out)));

    assert(rlp_fml_parent("/sdcard/firmware/a.bin", out, sizeof(out)));
    assert(strcmp(out, "/sdcard/firmware") == 0);
    assert(rlp_fml_parent("/sdcard/a.bin", out, sizeof(out)));
    assert(strcmp(out, "/sdcard") == 0);
    assert(!rlp_fml_parent("/sdcard", out, sizeof(out)));

    assert(strcmp(rlp_fml_basename("/sdcard/a/b.bin"), "b.bin") == 0);
    assert(rlp_fml_is_inside("/sdcard/a", "/sdcard/a"));
    assert(rlp_fml_is_inside("/sdcard/a", "/sdcard/a/b"));
    assert(!rlp_fml_is_inside("/sdcard/a", "/sdcard/ab"));

    assert(rlp_fml_is_bin("x.bin"));
    assert(rlp_fml_is_bin("X.BIN"));
    assert(!rlp_fml_is_bin(".bin"));
    assert(!rlp_fml_is_bin("x.txt"));

    assert(rlp_fml_safe_fw_name("../My App!.bin", out, sizeof(out)));
    assert(strcmp(out, "My_App.bin") == 0);
    assert(rlp_fml_safe_fw_name("///", out, sizeof(out)));
    assert(strcmp(out, "app.bin") == 0);

    assert(rlp_fml_cmp_entries(true, "z", false, "a") < 0);
    assert(rlp_fml_cmp_entries(false, "a", true, "z") > 0);
    assert(rlp_fml_cmp_entries(false, "abc", false, "ABD") < 0);
    assert(rlp_fml_cmp_entries(false, "Same", false, "same") == 0);

    uint8_t zero[32] = {0};
    uint8_t elf[32] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
    uint8_t img[32] = {0xFE, 0xDC, 0xBA, 0x98, 0x76, 0x54, 0x32, 0x10};
    char hex[17];
    assert(rlp_fml_src_app_hex(elf, img, hex));
    assert(strcmp(hex, "0123456789abcdef") == 0);
    assert(rlp_fml_src_app_hex(zero, img, hex));
    assert(strcmp(hex, "fedcba9876543210") == 0);
    assert(!rlp_fml_src_app_hex(zero, zero, hex));
    assert(hex[0] == '\0');

    rlp_fml_src_t sc, parsed;
    memset(&sc, 0, sizeof(sc));
    strcpy(sc.name, "My App");
    strcpy(sc.fid, "abc123");
    strcpy(sc.version, "1.2.3");
    strcpy(sc.date, "2026-12-22");
    strcpy(sc.app, "0123456789ABCDEF");
    char txt[RLP_FML_SRC_FILE_MAX];
    size_t n = rlp_fml_src_format(&sc, txt, sizeof(txt));
    assert(n > 0U);
    assert(rlp_fml_src_parse(txt, n, &parsed));
    assert(strcmp(parsed.name, "My App") == 0);
    assert(strcmp(parsed.fid, "abc123") == 0);
    assert(strcmp(parsed.version, "1.2.3") == 0);
    assert(strcmp(parsed.date, "2026-12-22") == 0);
    assert(strcmp(parsed.app, "0123456789abcdef") == 0);

    const char *crlf = "name=Bruce\r\nunknown=ignored\r\n\r\nfid=xyz\r\nversion=2.0\r\ndate=2026-01-02";
    assert(rlp_fml_src_parse(crlf, strlen(crlf), &parsed));
    assert(strcmp(parsed.name, "Bruce") == 0);
    assert(strcmp(parsed.fid, "xyz") == 0);
    assert(strcmp(parsed.version, "2.0") == 0);
    assert(strcmp(parsed.date, "2026-01-02") == 0);
    assert(parsed.app[0] == '\0');

    const char *bad_src[] = {
        "",
        "noequals\n",
        "=noval\n",
        "name=bad\tctrl\n",
        "name=bad\x01" "ctrl\n",
        "name=bad\x7f" "ctrl\n",
        "name=bad\rmid\n",
        "app=0123456789abcde\n",
        "app=0123456789abcdef0\n",
        "app=0123456789abcdeg\n",
        "date=2026-12-221\n",
        "version=123456789012345678901234\n",
        "fid=1234567890123456789012345678901234567890\n",
        "name=1234567890123456789012345678901234567890123456789012345678901234\n",
    };
    for (size_t i = 0; i < sizeof(bad_src) / sizeof(bad_src[0]); ++i) {
        assert(!rlp_fml_src_parse(bad_src[i], strlen(bad_src[i]), &parsed));
    }
    assert(!rlp_fml_src_parse("name=a\0b\n", 9U, &parsed));
    char huge[RLP_FML_SRC_FILE_MAX + 2U];
    memset(huge, 'a', sizeof(huge) - 1U);
    memcpy(huge, "x=", 2U);
    huge[sizeof(huge) - 1U] = '\n';
    assert(!rlp_fml_src_parse(huge, sizeof(huge), &parsed));

    /* Format skips app when absent */
    sc.app[0] = '\0';
    n = rlp_fml_src_format(&sc, txt, sizeof(txt));
    assert(n > 0U && strstr(txt, "app=") == NULL);

    printf("ALL SD FILES LOGIC TESTS PASSED!\n");
    return 0;
}
