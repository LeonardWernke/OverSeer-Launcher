#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "storage_manager/launcher_backup_logic.h"

static void test_build_and_match_names(void) {
    char name[RLP_BKP_NAME_MAX + 1U];
    char ver[32];
    uint32_t build = 0U;

    assert(rlp_bkp_build_filename("2.0.0", 200U, name, sizeof(name)));
    assert(strcmp(name, "launcher-2.0.0-b200.bin") == 0);
    assert(rlp_bkp_name_matches(name));
    assert(rlp_bkp_parse_filename(name, ver, sizeof(ver), &build));
    assert(strcmp(ver, "2.0.0") == 0);
    assert(build == 200U);

    assert(rlp_bkp_build_filename("2.1/rc 1:beta!", 215U, name, sizeof(name)));
    assert(strcmp(name, "launcher-2.1_rc_1_beta_-b215.bin") == 0);
    assert(rlp_bkp_name_matches(name));

    assert(rlp_bkp_build_filename("2.0-b3", 9U, name, sizeof(name)));
    assert(strcmp(name, "launcher-2.0-b3-b9.bin") == 0);
    assert(rlp_bkp_parse_filename(name, ver, sizeof(ver), &build));
    assert(strcmp(ver, "2.0-b3") == 0);
    assert(build == 9U);

    assert(rlp_bkp_build_filename("2..0", 1U, name, sizeof(name)));
    assert(strcmp(name, "launcher-2__0-b1.bin") == 0);
    assert(rlp_bkp_name_matches(name));

    assert(!rlp_bkp_build_filename(NULL, 1U, name, sizeof(name)));
    assert(!rlp_bkp_build_filename("", 1U, name, sizeof(name)));
    assert(!rlp_bkp_build_filename("2.0.0", 1U, name, 10U));

    assert(!rlp_bkp_name_matches(NULL));
    assert(!rlp_bkp_name_matches(""));
    assert(!rlp_bkp_name_matches("other-2.0.0-b200.bin"));
    assert(!rlp_bkp_name_matches("launcher-2.0.0-b200.bin.part"));
    assert(!rlp_bkp_name_matches("launcher-2.0.0-b200.bin.sig"));
    assert(!rlp_bkp_name_matches("launcher-2.0.0-b.bin"));
    assert(!rlp_bkp_name_matches("launcher-2.0.0-b12x.bin"));
    assert(!rlp_bkp_name_matches("launcher--b12.bin"));
    assert(!rlp_bkp_name_matches("launcher-2.0.0-12.bin"));
    assert(!rlp_bkp_name_matches("launcher-2..0-b12.bin"));
    assert(!rlp_bkp_name_matches("launcher-2/0-b12.bin"));
    assert(!rlp_bkp_name_matches("launcher-2 0-b12.bin"));
    assert(!rlp_bkp_name_matches("notes.txt"));
    assert(!rlp_bkp_name_matches("launcher-2.0.0-b999999999999999.bin"));
}

static void test_layout_and_move_home(void) {
    assert(!rlp_layout_is_home(0x1C0000U, 0x1C0000U));
    assert(!rlp_layout_is_home(0U, 0x260000U));
    assert(!rlp_layout_is_home(0x160000U, 0U));
    assert(rlp_layout_is_home(0x160000U, 0x260000U));

    assert(rlp_move_home_decide(false, 1U, false, 0U, 1000U, 0x160000U) == RLP_MOVE_HOME_NO);
    assert(rlp_move_home_decide(true,  0U, false, 0U, 1000U, 0x160000U) == RLP_MOVE_HOME_NO);
    assert(rlp_move_home_decide(true,  1U, true,  0U, 1000U, 0x160000U) == RLP_MOVE_HOME_WAIT_HEALTHY);
    assert(rlp_move_home_decide(true,  1U, false, 0U, 0U,    0x160000U) == RLP_MOVE_HOME_TOO_BIG);
    assert(rlp_move_home_decide(true,  1U, false, 0U, 0x160001U, 0x160000U) == RLP_MOVE_HOME_TOO_BIG);
    assert(rlp_move_home_decide(true,  1U, false, 3U, 0x160000U, 0x160000U) == RLP_MOVE_HOME_MAX_ATTEMPTS);
    assert(rlp_move_home_decide(true,  1U, false, 4U, 0x100000U, 0x160000U) == RLP_MOVE_HOME_MAX_ATTEMPTS);
    assert(rlp_move_home_decide(true,  1U, false, 0U, 0x160000U, 0x160000U) == RLP_MOVE_HOME_DO_MOVE);
    assert(rlp_move_home_decide(true,  1U, false, 2U, 0x100000U, 0x160000U) == RLP_MOVE_HOME_DO_MOVE);
}

static void test_record_encode_decode(void) {
    rlp_bkp_store_t st;
    memset(&st, 0, sizeof(st));

    rlp_bkp_record_t r1 = { "launcher-2.0.0-b200.bin", 1300000U, {0} };
    rlp_bkp_record_t r2 = { "launcher-2.1.0-b210.bin", 1320000U, {0} };
    rlp_bkp_record_t r3 = { "launcher-2.2.0-b220.bin", 1340000U, {0} };
    memset(r1.sha256, 0x11, sizeof(r1.sha256));
    memset(r2.sha256, 0x22, sizeof(r2.sha256));
    memset(r3.sha256, 0x33, sizeof(r3.sha256));

    rlp_bkp_store_upsert(&st, &r1);
    rlp_bkp_store_upsert(&st, &r2);
    assert(st.count == 2U);
    assert(strcmp(st.entries[0].name, r2.name) == 0);
    assert(strcmp(st.entries[1].name, r1.name) == 0);
    assert(rlp_bkp_store_find_sha(&st, r1.sha256) == 1);
    assert(rlp_bkp_store_find_name(&st, r2.name) == 0);

    rlp_bkp_store_upsert(&st, &r3);
    assert(st.count == 2U);
    assert(strcmp(st.entries[0].name, r3.name) == 0);
    assert(strcmp(st.entries[1].name, r2.name) == 0);
    assert(rlp_bkp_store_find_sha(&st, r1.sha256) == -1);

    uint8_t buf[RLP_BKP_STORE_MAX_ENC];
    size_t enc = rlp_bkp_store_encode(&st, buf, sizeof(buf));
    assert(enc > 0U);

    rlp_bkp_store_t dec;
    assert(rlp_bkp_store_decode(buf, enc, &dec));
    assert(dec.count == 2U);
    assert(strcmp(dec.entries[0].name, r3.name) == 0);
    assert(dec.entries[0].size_bytes == r3.size_bytes);
    assert(memcmp(dec.entries[0].sha256, r3.sha256, RLP_BKP_SHA256_LEN) == 0);
    assert(strcmp(dec.entries[1].name, r2.name) == 0);

    /* Truncated buffers must fail. */
    assert(!rlp_bkp_store_decode(buf, 0U, &dec));
    assert(!rlp_bkp_store_decode(buf, 7U, &dec));
    assert(!rlp_bkp_store_decode(buf, enc - 1U, &dec));
    /* Trailing garbage must fail. */
    buf[enc] = 0U;
    assert(!rlp_bkp_store_decode(buf, enc + 1U, &dec));
    /* Corrupt magic must fail. */
    buf[0] ^= 0xFFU;
    assert(!rlp_bkp_store_decode(buf, enc, &dec));
    buf[0] ^= 0xFFU;
    /* Corrupt version must fail. */
    buf[4] = 99U;
    assert(!rlp_bkp_store_decode(buf, enc, &dec));
    buf[4] = RLP_BKP_RECORD_VERSION;
    /* Corrupt count must fail. */
    buf[5] = RLP_BKP_MAX_KEEP + 1U;
    assert(!rlp_bkp_store_decode(buf, enc, &dec));
    buf[5] = 2U;

    /* Encode into too-small buffer must return 0. */
    assert(rlp_bkp_store_encode(&st, buf, enc - 1U) == 0U);

    /* Empty store round-trips. */
    rlp_bkp_store_t empty;
    memset(&empty, 0, sizeof(empty));
    size_t eenc = rlp_bkp_store_encode(&empty, buf, sizeof(buf));
    assert(eenc == 8U);
    assert(rlp_bkp_store_decode(buf, eenc, &dec));
    assert(dec.count == 0U);

    /* Reject bad name inside store. */
    rlp_bkp_store_t bad = empty;
    bad.count = 1U;
    strcpy(bad.entries[0].name, "bad.bin");
    bad.entries[0].size_bytes = 1234U;
    assert(rlp_bkp_store_encode(&bad, buf, sizeof(buf)) == 0U);
}

/* Test builds share a version number: each gets its own name, and all stay names of this version. */
static void test_same_version(void) {
    char a[RLP_BKP_NAME_MAX + 1U], v[33];
    uint32_t b = 0;
    assert(rlp_bkp_build_filename_nth("2.5.0", 250, 1, a, sizeof(a)) && !strcmp(a, "launcher-2.5.0-b250.bin"));
    assert(rlp_bkp_build_filename_nth("2.5.0", 250, 2, a, sizeof(a)) && !strcmp(a, "launcher-2.5.0-2-b250.bin"));
    assert(rlp_bkp_name_matches(a) && rlp_bkp_parse_filename(a, v, sizeof(v), &b) && b == 250U);
    assert(!rlp_bkp_build_filename_nth("", 250, 2, a, sizeof(a)) && !rlp_bkp_build_filename_nth(NULL, 250, 2, a, sizeof(a)));
    assert(!rlp_bkp_build_filename_nth("2.5.0", 250, 2, a, 10));
    char lng[80];
    memset(lng, '1', sizeof(lng));
    lng[62] = '\0';
    assert(!rlp_bkp_build_filename_nth(lng, 250, 9, a, sizeof(a)));
}

int main(void) {
    test_same_version();
    test_build_and_match_names();
    test_layout_and_move_home();
    test_record_encode_decode();
    printf("PASS test_launcher_backup_logic\n");
    return 0;
}
