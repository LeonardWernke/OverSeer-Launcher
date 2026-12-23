#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "update_manager/manifest_logic.h"

#define HW_ID    "ESP32-2432S024R"
#define HW_REV   301
#define OTA_MAX  1835008U
#define SHA_HEX  "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1eff"

#define SET(field, text) snprintf(field, sizeof(field), "%s", text)

static rlp_manifest_t valid_manifest(void) {
    rlp_manifest_t m;
    memset(&m, 0, sizeof(m));
    SET(m.version, "2.1.0");
    m.build_number = 210;
    SET(m.target_board, HW_ID);
    m.hw_rev_max = 399;
    SET(m.min_fw_version, "1.0.0");
    m.min_bootloader_major = 1;
    SET(m.channel, "stable");
    SET(m.binary_filename, "firmware.bin");
    m.binary_size = 1268880;
    SET(m.sha256, SHA_HEX);
    SET(m.signature_filename, "firmware.bin.sig");
    return m;
}

static rlp_manifest_result_t check_on(const rlp_manifest_t *m, uint16_t hw_rev, const char *channel) {
    rlp_fw_meta_t cur;
    memset(&cur, 0, sizeof(cur));
    SET(cur.version, "2.0.0");
    cur.build_number = 200;
    return rlp_manifest_validate(m, &cur, HW_ID, hw_rev, 1, OTA_MAX, channel);
}

static rlp_manifest_result_t check(const rlp_manifest_t *m) {
    return check_on(m, HW_REV, "stable");
}

static void test_required_fields(void) {
    rlp_manifest_t m = valid_manifest();
    assert(check(&m) == RLP_MAN_OK);
    assert(check(NULL) == RLP_MAN_ERR_PARSE);

    m = valid_manifest(); m.version[0] = '\0';         assert(check(&m) == RLP_MAN_ERR_MISSING_FIELD);
    m = valid_manifest(); m.target_board[0] = '\0';    assert(check(&m) == RLP_MAN_ERR_MISSING_FIELD);
    m = valid_manifest(); m.binary_filename[0] = '\0'; assert(check(&m) == RLP_MAN_ERR_MISSING_FIELD);
    m = valid_manifest(); m.binary_size = 0;           assert(check(&m) == RLP_MAN_ERR_MISSING_FIELD);
    m = valid_manifest(); m.sha256[0] = '\0';          assert(check(&m) == RLP_MAN_ERR_MISSING_FIELD);
    printf("  PASS test_required_fields\n");
}

static void test_unsafe_filenames_and_digest_format(void) {
    static const char *const bad[] = { "../x.bin", "a/b.bin", "a\\b.bin", "a b.bin", "x;y.bin" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        rlp_manifest_t m = valid_manifest();
        SET(m.binary_filename, bad[i]);
        assert(check(&m) == RLP_MAN_ERR_MISSING_FIELD);
        m = valid_manifest();
        SET(m.signature_filename, bad[i]);
        assert(check(&m) == RLP_MAN_ERR_MISSING_FIELD);
    }
    rlp_manifest_t m = valid_manifest(); m.sha256[63] = '\0'; assert(check(&m) == RLP_MAN_ERR_BAD_SHA256);
    m = valid_manifest(); m.sha256[0] = 'g';                  assert(check(&m) == RLP_MAN_ERR_BAD_SHA256);
    printf("  PASS test_unsafe_filenames_and_digest_format\n");
}

static void test_hardware_and_size_limits(void) {
    rlp_manifest_t m = valid_manifest();
    SET(m.target_board, "ESP32-2432S028R");
    assert(check(&m) == RLP_MAN_ERR_BOARD_MISMATCH);

    m = valid_manifest(); m.hw_rev_min = 300; m.hw_rev_max = 310;
    assert(check_on(&m, 299, "stable") == RLP_MAN_ERR_HW_REV);
    assert(check_on(&m, 300, "stable") == RLP_MAN_OK);
    assert(check_on(&m, 310, "stable") == RLP_MAN_OK);
    assert(check_on(&m, 311, "stable") == RLP_MAN_ERR_HW_REV);

    m = valid_manifest(); m.min_bootloader_major = 2; assert(check(&m) == RLP_MAN_ERR_BOOTLOADER_OLD);
    m = valid_manifest(); m.binary_size = OTA_MAX;      assert(check(&m) == RLP_MAN_OK);
    m = valid_manifest(); m.binary_size = OTA_MAX + 1U; assert(check(&m) == RLP_MAN_ERR_SIZE_OVERFLOW);
    printf("  PASS test_hardware_and_size_limits\n");
}

static void test_channel_and_version_rules(void) {
    rlp_manifest_t m = valid_manifest();
    SET(m.channel, "beta");
    assert(check_on(&m, HW_REV, "stable") == RLP_MAN_ERR_CHANNEL);
    assert(check_on(&m, HW_REV, "beta") == RLP_MAN_OK);

    m = valid_manifest(); SET(m.version, "not-a-version"); assert(check(&m) == RLP_MAN_ERR_BAD_VERSION);
    m = valid_manifest(); SET(m.min_fw_version, "2.0.1");  assert(check(&m) == RLP_MAN_ERR_DEPENDENCY_FW);
    m = valid_manifest(); SET(m.min_fw_version, "2.0.0");  assert(check(&m) == RLP_MAN_OK);
    m = valid_manifest(); SET(m.version, "1.9.9");         assert(check(&m) == RLP_MAN_ERR_DOWNGRADE);
    m = valid_manifest(); SET(m.version, "2.0.0-rc1");     assert(check(&m) == RLP_MAN_ERR_DOWNGRADE);

    m = valid_manifest(); SET(m.version, "2.0.0");
    m.build_number = 199; assert(check(&m) == RLP_MAN_ERR_DOWNGRADE);
    m.build_number = 200; assert(check(&m) == RLP_MAN_OK);
    m.build_number = 201; assert(check(&m) == RLP_MAN_OK);
    printf("  PASS test_channel_and_version_rules\n");
}

static void test_parse_json(void) {
    rlp_manifest_t m;
    assert(rlp_manifest_parse_json(
        "{\"version\":\"2.1.0\",\"build_number\":210,\"target_board\":\"" HW_ID "\",\"hw_rev_min\":1,"
        "\"hw_rev_max\":399,\"min_fw_version\":\"1.0.0\",\"min_bootloader_major\":1,\"channel\":\"stable\","
        "\"binary_filename\":\"firmware.bin\",\"binary_size\":1268880,\"sha256\":\"" SHA_HEX "\","
        "\"signature_filename\":\"firmware.bin.sig\"}", &m));
    assert(strcmp(m.version, "2.1.0") == 0 && m.build_number == 210 && m.hw_rev_min == 1);
    assert(m.binary_size == 1268880 && strcmp(m.sha256, SHA_HEX) == 0);
    assert(check(&m) == RLP_MAN_OK);

    /* Absent optional fields get defaults; wrong types are treated as absent */
    assert(rlp_manifest_parse_json("{\"version\":7}", &m));
    assert(m.version[0] == '\0' && m.hw_rev_min == 0 && m.hw_rev_max == 9999 && m.min_bootloader_major == 1);
    assert(check(&m) == RLP_MAN_ERR_MISSING_FIELD);

    assert(!rlp_manifest_parse_json("{\"version\":\"2.1.0\",", &m));
    assert(!rlp_manifest_parse_json("[{\"version\":\"2.1.0\"}]", &m));
    assert(!rlp_manifest_parse_json("", &m));
    assert(!rlp_manifest_parse_json(NULL, &m));
    assert(!rlp_manifest_parse_json("{}", NULL));
    printf("  PASS test_parse_json\n");
}

static void test_digest_matches(void) {
    uint8_t digest[32];
    for (int i = 0; i < 32; ++i) digest[i] = (uint8_t)i;
    digest[31] = 0xFF;

    rlp_manifest_t m = valid_manifest();
    assert(rlp_manifest_digest_matches(&m, digest));
    for (int i = 0; i < 64; ++i) m.sha256[i] = (char)toupper((unsigned char)m.sha256[i]);
    assert(rlp_manifest_digest_matches(&m, digest));

    /* Every single-bit difference must be caught */
    for (int bit = 0; bit < 256; ++bit) {
        digest[bit / 8] ^= (uint8_t)(1U << (bit % 8));
        assert(!rlp_manifest_digest_matches(&m, digest));
        digest[bit / 8] ^= (uint8_t)(1U << (bit % 8));
    }
    assert(!rlp_manifest_digest_matches(NULL, digest));
    assert(!rlp_manifest_digest_matches(&m, NULL));
    printf("  PASS test_digest_matches\n");
}

int main(void) {
    printf("=== RL Phantom 2.4 Manifest Unit Tests ===\n");
    test_required_fields();
    test_unsafe_filenames_and_digest_format();
    test_hardware_and_size_limits();
    test_channel_and_version_rules();
    test_parse_json();
    test_digest_matches();
    printf("ALL MANIFEST UNIT TESTS PASSED!\n");
    return 0;
}
