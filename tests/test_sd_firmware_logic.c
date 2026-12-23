#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "storage_manager/sd_firmware_logic.h"

static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void build_valid_header(uint8_t buf[RLP_SD_FW_HEADER_MIN_LEN],
                               const char *name, const char *ver) {
    memset(buf, 0, RLP_SD_FW_HEADER_MIN_LEN);
    buf[0] = RLP_SD_FW_IMG_MAGIC;
    put_le16(buf + 12U, RLP_SD_FW_CHIP_ESP32);
    put_le32(buf + RLP_SD_FW_APP_DESC_OFFSET, RLP_SD_FW_APP_DESC_MAGIC);
    if (ver) {
        size_t n = strlen(ver);
        if (n > 31U) n = 31U;
        memcpy(buf + RLP_SD_FW_APP_DESC_OFFSET + 16U, ver, n);
    }
    if (name) {
        size_t n = strlen(name);
        if (n > 31U) n = 31U;
        memcpy(buf + RLP_SD_FW_APP_DESC_OFFSET + 48U, name, n);
    }
}

static void test_name_filter(void) {
    assert(rlp_sd_fw_check_name(NULL) == RLP_SD_NAME_IGNORE);
    assert(rlp_sd_fw_check_name("") == RLP_SD_NAME_IGNORE);
    assert(rlp_sd_fw_check_name(".") == RLP_SD_NAME_IGNORE);
    assert(rlp_sd_fw_check_name("..") == RLP_SD_NAME_IGNORE);
    assert(rlp_sd_fw_check_name(".hidden.bin") == RLP_SD_NAME_IGNORE);
    assert(rlp_sd_fw_check_name(".bin") == RLP_SD_NAME_IGNORE);
    assert(rlp_sd_fw_check_name("readme.txt") == RLP_SD_NAME_IGNORE);
    assert(rlp_sd_fw_check_name("app.bin.sig") == RLP_SD_NAME_IGNORE);
    assert(rlp_sd_fw_check_name("dir/app.bin") == RLP_SD_NAME_IGNORE);
    assert(rlp_sd_fw_check_name("dir\\app.bin") == RLP_SD_NAME_IGNORE);
    assert(rlp_sd_fw_check_name("bad\nname.bin") == RLP_SD_NAME_IGNORE);
    assert(rlp_sd_fw_check_name("bad\x01name.bin") == RLP_SD_NAME_IGNORE);
    assert(rlp_sd_fw_check_name("bad\x7fname.bin") == RLP_SD_NAME_IGNORE);

    assert(rlp_sd_fw_check_name("a.bin") == RLP_SD_NAME_OK);
    assert(rlp_sd_fw_check_name("my_app-1.0.BIN") == RLP_SD_NAME_OK);
    assert(rlp_sd_fw_check_name("TestApp.Bin") == RLP_SD_NAME_OK);

    /* Exactly 63 bytes: accepted. */
    char ok63[64];
    memset(ok63, 'a', 59);
    memcpy(ok63 + 59, ".bin", 5);
    assert(strlen(ok63) == RLP_SD_FW_NAME_MAX);
    assert(rlp_sd_fw_check_name(ok63) == RLP_SD_NAME_OK);

    /* 64 bytes: skipped and reported as too long, never truncated. */
    char long64[65];
    memset(long64, 'a', 60);
    memcpy(long64 + 60, ".bin", 5);
    assert(strlen(long64) == RLP_SD_FW_NAME_MAX + 1U);
    assert(rlp_sd_fw_check_name(long64) == RLP_SD_NAME_TOO_LONG);

    /* Non-.bin file with long name is simply ignored. */
    char long_txt[70];
    memset(long_txt, 'b', 65);
    memcpy(long_txt + 65, ".txt", 5);
    assert(rlp_sd_fw_check_name(long_txt) == RLP_SD_NAME_IGNORE);
}

static void test_header_parse(void) {
    uint8_t buf[RLP_SD_FW_HEADER_MIN_LEN];
    rlp_sd_fw_header_t hdr;

    assert(!rlp_sd_fw_parse_header(NULL, sizeof(buf), &hdr));
    assert(!rlp_sd_fw_parse_header(buf, sizeof(buf), NULL));

    build_valid_header(buf, "demo_app", "1.2.3");
    assert(rlp_sd_fw_parse_header(buf, sizeof(buf), &hdr));
    assert(hdr.valid);
    assert(strcmp(hdr.app_name, "demo_app") == 0);
    assert(strcmp(hdr.app_version, "1.2.3") == 0);

    /* Truncated buffers must fail cleanly. */
    assert(!rlp_sd_fw_parse_header(buf, 0U, &hdr));
    assert(!hdr.valid);
    assert(!rlp_sd_fw_parse_header(buf, 31U, &hdr));
    assert(!rlp_sd_fw_parse_header(buf, 112U, &hdr));
    assert(!rlp_sd_fw_parse_header(buf, RLP_SD_FW_HEADER_MIN_LEN - 1U, &hdr));

    /* Bad image magic. */
    build_valid_header(buf, "demo", "1.0");
    buf[0] = 0xEA;
    assert(!rlp_sd_fw_parse_header(buf, sizeof(buf), &hdr));
    assert(!hdr.valid);

    /* Wrong chip id (e.g. ESP32-S3 = 0x0009). */
    build_valid_header(buf, "demo", "1.0");
    put_le16(buf + 12U, 0x0009U);
    assert(!rlp_sd_fw_parse_header(buf, sizeof(buf), &hdr));

    /* Wrong app descriptor magic. */
    build_valid_header(buf, "demo", "1.0");
    put_le32(buf + RLP_SD_FW_APP_DESC_OFFSET, 0x12345678U);
    assert(!rlp_sd_fw_parse_header(buf, sizeof(buf), &hdr));

    /* Hostile non-NUL-terminated strings must be NUL-terminated and bounded. */
    build_valid_header(buf, NULL, NULL);
    memset(buf + RLP_SD_FW_APP_DESC_OFFSET + 16U, 'V', 32U);
    memset(buf + RLP_SD_FW_APP_DESC_OFFSET + 48U, 'N', 32U);
    assert(rlp_sd_fw_parse_header(buf, sizeof(buf), &hdr));
    assert(hdr.valid);
    assert(strlen(hdr.app_version) == 31U);
    assert(strlen(hdr.app_name) == 31U);
    assert(hdr.app_version[31] == '\0');
    assert(hdr.app_name[31] == '\0');
}

static void test_install_decision(void) {
    /* Unsigned file: allowed only when setting is ON. */
    assert(rlp_sd_fw_decide_install(false, RLP_SD_SIG_OK, false) == RLP_SD_DENY_UNSIGNED_DISABLED);
    assert(!rlp_sd_fw_decision_allows(rlp_sd_fw_decide_install(false, RLP_SD_SIG_OK, false)));
    assert(rlp_sd_fw_decide_install(false, RLP_SD_SIG_INVALID, false) == RLP_SD_DENY_UNSIGNED_DISABLED);

    assert(rlp_sd_fw_decide_install(false, RLP_SD_SIG_OK, true) == RLP_SD_ALLOW_UNSIGNED);
    assert(rlp_sd_fw_decision_allows(rlp_sd_fw_decide_install(false, RLP_SD_SIG_OK, true)));
    assert(rlp_sd_fw_decide_install(false, RLP_SD_SIG_INVALID, true) == RLP_SD_ALLOW_UNSIGNED);

    /* Signed file: valid signature allowed regardless of unsigned setting. */
    assert(rlp_sd_fw_decide_install(true, RLP_SD_SIG_OK, false) == RLP_SD_ALLOW_SIGNED);
    assert(rlp_sd_fw_decide_install(true, RLP_SD_SIG_OK, true) == RLP_SD_ALLOW_SIGNED);
    assert(rlp_sd_fw_decision_allows(RLP_SD_ALLOW_SIGNED));

    /* A file with a .sig that does not verify is ALWAYS refused, even if unsigned is allowed. */
    rlp_sd_sig_result_t bad_sigs[] = {
        RLP_SD_SIG_NO_PUBKEY,
        RLP_SD_SIG_REVOKED_KEY,
        RLP_SD_SIG_INVALID,
        RLP_SD_SIG_ERROR,
    };
    for (size_t i = 0; i < sizeof(bad_sigs) / sizeof(bad_sigs[0]); ++i) {
        rlp_sd_install_decision_t d_off = rlp_sd_fw_decide_install(true, bad_sigs[i], false);
        rlp_sd_install_decision_t d_on  = rlp_sd_fw_decide_install(true, bad_sigs[i], true);
        assert(!rlp_sd_fw_decision_allows(d_off));
        assert(!rlp_sd_fw_decision_allows(d_on));
        assert(rlp_sd_fw_decision_str(d_on) != NULL);
    }
}

static void test_upload_name(void) {
    char max[70];
    assert(rlp_sd_fw_upload_name_ok("weather-1.bin"));
    assert(rlp_sd_fw_upload_name_ok("My-App_2.bin.sig"));
    const char *bad[] = { "", ".bin", ".x.bin", "../x.bin", "a/b.bin", "a b.bin", "a%2e.bin", "x.txt",
                          "x.sig", ".sig", "x.bin.sig.sig", "x.bin\n", "caf\xC3\xA9.bin" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) assert(!rlp_sd_fw_upload_name_ok(bad[i]));
    assert(!rlp_sd_fw_upload_name_ok(NULL));
    memset(max, 'a', sizeof(max));
    strcpy(max + 59, ".bin");
    assert(rlp_sd_fw_upload_name_ok(max));
    strcpy(max + 59, ".bin.sig");
    assert(rlp_sd_fw_upload_name_ok(max));
    memset(max, 'a', sizeof(max));
    strcpy(max + 60, ".bin");
    assert(!rlp_sd_fw_upload_name_ok(max));
}

typedef struct {
    const uint8_t *data;
    size_t         size;
} mem_img_t;

static bool mem_read(void *ctx, uint32_t off, void *buf, size_t len) {
    const mem_img_t *m = (const mem_img_t *)ctx;
    if (!m || !m->data || !buf) return false;
    if (off > m->size || len > m->size - off) return false;
    memcpy(buf, m->data + off, len);
    return true;
}

static void put_part(uint8_t *img, uint32_t idx, uint8_t type, uint8_t subtype,
                     uint32_t off, uint32_t size, const char *label) {
    uint8_t *p = img + RLP_SD_FW_PART_TABLE_OFF + idx * RLP_SD_FW_PART_ENTRY_SIZE;
    memset(p, 0, RLP_SD_FW_PART_ENTRY_SIZE);
    p[0] = 0xAAU;
    p[1] = 0x50U;
    p[2] = type;
    p[3] = subtype;
    put_le32(p + 4U, off);
    put_le32(p + 8U, size);
    if (label) {
        size_t n = strlen(label);
        if (n > 15U) n = 15U;
        memcpy(p + 12U, label, n);
    }
}

static void put_part_md5(uint8_t *img, uint32_t idx) {
    uint8_t *p = img + RLP_SD_FW_PART_TABLE_OFF + idx * RLP_SD_FW_PART_ENTRY_SIZE;
    memset(p, 0, RLP_SD_FW_PART_ENTRY_SIZE);
    p[0] = 0xEBU;
    p[1] = 0xEBU;
}

/* Returns exact padded image length (including optional 32-byte hash). */
static uint32_t write_synth_app(uint8_t *dst, uint16_t chip_id,
                                uint8_t seg_count, uint32_t seg0_len,
                                uint32_t seg1_len, uint8_t hash_appended,
                                const char *name, const char *ver,
                                const uint8_t sha[32]) {
    uint8_t hdr[RLP_SD_FW_HEADER_MIN_LEN];
    build_valid_header(hdr, name, ver);
    put_le16(hdr + 12U, chip_id);
    hdr[1] = seg_count;
    hdr[23] = hash_appended;
    put_le32(hdr + 24U + 4U, seg0_len);
    if (sha) {
        memcpy(hdr + RLP_SD_FW_APP_DESC_OFFSET + 144U, sha, 32U);
    }
    memcpy(dst, hdr, sizeof(hdr));

    uint32_t pos = 24U + 8U + seg0_len;
    if (seg_count >= 2U) {
        put_le32(dst + pos + 4U, seg1_len);
        pos += 8U + seg1_len;
    }
    uint32_t rem = (pos + 1U) % 16U;
    uint32_t pad = rem ? (16U - rem) : 0U;
    pos += 1U + pad;
    if (hash_appended == 1U) {
        pos += 32U;
    }
    return pos;
}

static void assert_err_str_ok(rlp_sd_fw_locate_err_t e) {
    const char *s = rlp_sd_fw_locate_err_str(e);
    assert(s != NULL);
    size_t len = strlen(s);
    assert(len > 0U && len <= 30U);
    for (size_t i = 0U; i < len; ++i) {
        assert((unsigned char)s[i] >= 0x20U && (unsigned char)s[i] <= 0x7EU);
    }
}

static void test_same_build(void) {
    uint8_t z[32];
    uint8_t a[32];
    uint8_t b[32];
    memset(z, 0, sizeof(z));
    memset(a, 0x11, sizeof(a));
    memset(b, 0x11, sizeof(b));

    assert(!rlp_sd_fw_same_build(NULL, a));
    assert(!rlp_sd_fw_same_build(a, NULL));
    assert(!rlp_sd_fw_same_build(z, z));
    assert(!rlp_sd_fw_same_build(z, a));
    assert(!rlp_sd_fw_same_build(a, z));
    assert(rlp_sd_fw_same_build(a, b));
    b[31] ^= 0x01U;
    assert(!rlp_sd_fw_same_build(a, b));
}

static void test_locate_app(void) {
    const size_t cap = 0x20000U;
    uint8_t *buf = (uint8_t *)malloc(cap);
    assert(buf != NULL);
    rlp_sd_fw_app_info_t info;
    uint8_t sha[32];
    for (size_t i = 0U; i < sizeof(sha); ++i) sha[i] = (uint8_t)(i + 1U);

    /* Validate all error strings (<=30 chars ASCII). */
    assert_err_str_ok(RLP_SD_LOC_OK);
    assert_err_str_ok(RLP_SD_LOC_NOT_APP);
    assert_err_str_ok(RLP_SD_LOC_WRONG_CHIP);
    assert_err_str_ok(RLP_SD_LOC_BAD_TABLE);
    assert_err_str_ok(RLP_SD_LOC_NO_APP);
    assert_err_str_ok(RLP_SD_LOC_DAMAGED);

    /* 1. Plain image at offset 0. */
    memset(buf, 0xFF, cap);
    build_valid_header(buf, "plain_app", "2.1.0");
    memcpy(buf + RLP_SD_FW_APP_DESC_OFFSET + 144U, sha, 32U);
    mem_img_t m = { buf, 4096U };
    assert(rlp_sd_fw_locate_app(mem_read, &m, 4096U, &info) == RLP_SD_LOC_OK);
    assert(info.kind == RLP_SD_FW_KIND_PLAIN);
    assert(info.app_offset == 0U);
    assert(info.app_size == 4096U);
    assert(info.header.valid);
    assert(strcmp(info.header.app_name, "plain_app") == 0);
    assert(strcmp(info.header.app_version, "2.1.0") == 0);
    assert(memcmp(info.elf_sha256, sha, 32U) == 0);
    assert(!info.has_data_fs);

    /* 2. Plain S3 image -> WRONG_CHIP. */
    put_le16(buf + 12U, 0x0009U);
    assert(rlp_sd_fw_locate_app(mem_read, &m, 4096U, &info) == RLP_SD_LOC_WRONG_CHIP);

    /* 3. Small non-app garbage -> NOT_APP. */
    memset(buf, 0x42, 1024U);
    m.size = 1024U;
    assert(rlp_sd_fw_locate_app(mem_read, &m, 1024U, &info) == RLP_SD_LOC_NOT_APP);

    /* 4. Large non-app garbage (no partition table) -> NOT_APP. */
    memset(buf, 0x42, 0x10000U);
    m.size = 0x10000U;
    assert(rlp_sd_fw_locate_app(mem_read, &m, 0x10000U, &info) == RLP_SD_LOC_NOT_APP);

    /* 5. Merged full-flash with factory + ota_0 (must pick factory) and unpadded hash=0. */
    memset(buf, 0xFF, cap);
    put_part(buf, 0U, 0x01U, 0x02U, 0x9000U, 0x5000U, "nvs");
    put_part(buf, 1U, 0x00U, 0x10U, 0x10000U, 0x4000U, "ota_0");
    put_part(buf, 2U, 0x00U, 0x00U, 0x14000U, 0x4000U, "factory");
    put_part_md5(buf, 3U);
    write_synth_app(buf + 0x10000U, RLP_SD_FW_CHIP_ESP32, 1U, 260U, 0U, 0U, "ota_app", "0.9", sha);
    uint32_t fac_len = write_synth_app(buf + 0x14000U, RLP_SD_FW_CHIP_ESP32, 2U, 260U, 100U, 0U,
                                       "fac_app", "1.0", sha);
    m.size = cap;
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_OK);
    assert(info.kind == RLP_SD_FW_KIND_FULL_FLASH);
    assert(info.app_offset == 0x14000U);
    assert(info.app_size == fac_len);
    assert(strcmp(info.header.app_name, "fac_app") == 0);
    assert(strcmp(info.header.app_version, "1.0") == 0);
    assert(memcmp(info.elf_sha256, sha, 32U) == 0);
    assert(!info.has_data_fs);

    /* 6. Merged with only ota_0, padding needed, hash_appended = 1. */
    memset(buf, 0xFF, cap);
    put_part(buf, 0U, 0x00U, 0x10U, 0x10000U, 0x4000U, "ota_0");
    /* 24 + 8 + 256 = 288; +1 checksum = 289 -> pad 15 -> 304; +32 hash = 336. */
    uint32_t ota_len = write_synth_app(buf + 0x10000U, RLP_SD_FW_CHIP_ESP32, 1U, 256U, 0U, 1U,
                                       "ota_only", "3.0", sha);
    assert(ota_len == 336U);
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_OK);
    assert(info.kind == RLP_SD_FW_KIND_FULL_FLASH);
    assert(info.app_offset == 0x10000U);
    assert(info.app_size == 336U);
    assert(strcmp(info.header.app_name, "ota_only") == 0);

    /* 7. Exact unpadded boundary (24 + 8 + 263 = 295 -> +1 = 296? Need 31 mod 16:
          24 + 8 + 271 = 303; +1 checksum = 304 (pad 0), +32 hash = 336). */
    memset(buf, 0xFF, cap);
    put_part(buf, 0U, 0x00U, 0x10U, 0x10000U, 0x4000U, "ota_0");
    uint32_t len_exact = write_synth_app(buf + 0x10000U, RLP_SD_FW_CHIP_ESP32, 1U, 271U, 0U, 1U,
                                         "exact", "3.1", sha);
    assert(len_exact == 336U);
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_OK);
    assert(info.app_size == 336U);

    /* 8. Truncated file inside image (missing 1 byte of hash). */
    m.size = 0x10000U + len_exact - 1U;
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)m.size, &info) == RLP_SD_LOC_DAMAGED);

    /* 9. Segment length 0xFFFFFFF0 (overflow guard). */
    memset(buf, 0xFF, cap);
    put_part(buf, 0U, 0x00U, 0x10U, 0x10000U, 0x4000U, "ota_0");
    write_synth_app(buf + 0x10000U, RLP_SD_FW_CHIP_ESP32, 1U, 0xFFFFFFF0U, 0U, 0U,
                    "boom", "1.0", sha);
    m.size = cap;
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_DAMAGED);

    /* 10. Segment count 0 and 17 rejected. */
    write_synth_app(buf + 0x10000U, RLP_SD_FW_CHIP_ESP32, 0U, 256U, 0U, 0U, "z", "1", sha);
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_DAMAGED);
    write_synth_app(buf + 0x10000U, RLP_SD_FW_CHIP_ESP32, 17U, 256U, 0U, 0U, "m", "1", sha);
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_DAMAGED);

    /* 11. Partition table with no app entry -> NO_APP. */
    memset(buf, 0xFF, cap);
    put_part(buf, 0U, 0x01U, 0x02U, 0x9000U, 0x5000U, "nvs");
    put_part(buf, 1U, 0x01U, 0x82U, 0x18000U, 0x4000U, "spiffs");
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_NO_APP);

    /* 12. Partition table corrupted after first valid entry -> BAD_TABLE. */
    memset(buf, 0xFF, cap);
    put_part(buf, 0U, 0x01U, 0x02U, 0x9000U, 0x5000U, "nvs");
    memset(buf + RLP_SD_FW_PART_TABLE_OFF + 32U, 0x12, 32U);
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_BAD_TABLE);

    /* 13. Full-flash S3 chip id -> WRONG_CHIP. */
    memset(buf, 0xFF, cap);
    put_part(buf, 0U, 0x00U, 0x00U, 0x10000U, 0x4000U, "factory");
    write_synth_app(buf + 0x10000U, 0x0009U, 1U, 256U, 0U, 0U, "s3app", "1.0", sha);
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_WRONG_CHIP);

    /* 14. App offset beyond file size -> DAMAGED. */
    memset(buf, 0xFF, cap);
    put_part(buf, 0U, 0x00U, 0x00U, 0x50000U, 0x4000U, "factory");
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_DAMAGED);

    /* 15. Data partition (0x81/0x82/0x83): blank vs non-blank. */
    memset(buf, 0xFF, cap);
    put_part(buf, 0U, 0x00U, 0x10U, 0x10000U, 0x4000U, "ota_0");
    put_part(buf, 1U, 0x01U, 0x82U, 0x18000U, 0x4000U, "spiffs");
    write_synth_app(buf + 0x10000U, RLP_SD_FW_CHIP_ESP32, 1U, 256U, 0U, 0U, "fsapp", "1.0", sha);
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_OK);
    assert(!info.has_data_fs);

    buf[0x18000U + 15U] = 0x55U;
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_OK);
    assert(info.has_data_fs);

    /* Test 0x83 (LittleFS) and 0x81 (FAT). */
    put_part(buf, 1U, 0x01U, 0x83U, 0x18000U, 0x4000U, "littlefs");
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_OK);
    assert(info.has_data_fs);

    put_part(buf, 1U, 0x01U, 0x81U, 0x18000U, 0x4000U, "fat");
    assert(rlp_sd_fw_locate_app(mem_read, &m, (uint32_t)cap, &info) == RLP_SD_LOC_OK);
    assert(info.has_data_fs);

    free(buf);
}

int main(void) {
    test_upload_name();
    test_name_filter();
    test_header_parse();
    test_install_decision();
    test_same_build();
    test_locate_app();
    printf("ALL SD FIRMWARE LOGIC TESTS PASSED!\n");
    return 0;
}
