#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "app_manager/sd_files_logic.h"

int main(void) {
    assert(rlp_fml_path_ok("/sdcard"));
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

    printf("ALL SD FILES LOGIC TESTS PASSED!\n");
    return 0;
}
