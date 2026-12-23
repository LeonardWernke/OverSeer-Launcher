/* Usage: test_app_space_logic [reference partitions.bin]. Built with -Ifirmware/core. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "app_manager/app_space_logic.h"

static void fake_md5(const uint8_t *d, size_t n, uint8_t out[16]) {
    memset(out, 0, 16);
    for (size_t i = 0; i < n; ++i) out[i % 16] ^= d[i];
}

static rlp_space_plan_t make(uint8_t n, const uint32_t *size, const bool *content) {
    static const char *names[] = { "spiffs", "ffat", "assets" };
    rlp_space_plan_t p;
    memset(&p, 0, sizeof(p));
    p.count = n;
    for (uint8_t i = 0; i < n; ++i) {
        strcpy(p.data[i].label, names[i]);
        p.data[i].subtype = (uint8_t)(0x82U - (i & 1U));
        p.data[i].size = size[i];
        p.data[i].has_content = content[i];
    }
    return p;
}

int main(int argc, char **argv) {
    static uint8_t t[RLP_SPACE_TABLE_LEN];
    rlp_space_plan_t p;

    memset(&p, 0, sizeof(p));
    assert(rlp_space_plan(1U, &p) == RLP_SPACE_OK && p.app_size == RLP_SPACE_SIZE);
    assert(rlp_space_plan(RLP_SPACE_SIZE, &p) == RLP_SPACE_OK);
    assert(rlp_space_plan(RLP_SPACE_SIZE + 1U, &p) == RLP_SPACE_APP_TOO_BIG);
    assert(rlp_space_plan(0U, &p) == RLP_SPACE_BAD_INPUT);
    assert(rlp_space_build_table(&p, fake_md5, t));
    assert(t[7 * 32] == 0xFF && t[6 * 32] == 0xEB);
    if (argc > 1) { /* Reference made from the CSV file */
        uint8_t ref[6 * 32];
        FILE *f = fopen(argv[1], "rb");
        assert(f && fread(ref, 1, sizeof(ref), f) == sizeof(ref));
        fclose(f);
        for (int i = 0; i < 6; ++i) { /* Same entries; the CSV tool needs address order */
            int found = 0;
            for (int j = 0; j < 6; ++j) found += memcmp(ref + 32 * i, t + 32 * j, 32) == 0;
            assert(found == 1);
        }
        puts("  PASS default table equals the CSV table");
    }

    /* Shipped data keeps its size, empty data shrinks, then disappears */
    p = make(1, (uint32_t[]){ 0x160000U }, (bool[]){ true });
    assert(rlp_space_plan(0x130000U, &p) == RLP_SPACE_OK);
    assert(p.app_size == 0x130000U && p.data[0].offset == 0x130000U && p.data[0].size == 0x160000U);
    p = make(1, (uint32_t[]){ 0x160000U }, (bool[]){ true });
    assert(rlp_space_plan(0x130001U, &p) == RLP_SPACE_DATA_TOO_BIG);
    p = make(1, (uint32_t[]){ 0x160000U }, (bool[]){ false });
    assert(rlp_space_plan(0x200000U, &p) == RLP_SPACE_OK);
    assert(p.data[0].size == 0x90000U && p.app_size == 0x200000U);
    p = make(1, (uint32_t[]){ 0x160000U }, (bool[]){ false });
    assert(rlp_space_plan(0x281000U, &p) == RLP_SPACE_OK && p.count == 0U && p.app_size == RLP_SPACE_SIZE);
    p = make(3, (uint32_t[]){ 0x200000U, 0x4B000U, 0x96000U }, (bool[]){ false, true, true });
    assert(rlp_space_plan(0x100000U, &p) == RLP_SPACE_OK && p.count == 3U);
    assert(p.data[1].size == 0x4B000U && p.data[2].offset + p.data[2].size == RLP_SPACE_SIZE);
    assert(p.app_size >= 0x100000U && p.data[0].offset == p.app_size);

    /* The app's own settings: always at the same place, in front of nothing, dropped only for an
     * app that needs the space and brought no data */
    p = make(2, (uint32_t[]){ 0x160000U, 0x20000U }, (bool[]){ false, true });
    p.own_nvs = true;
    assert(rlp_space_plan(0x100000U, &p) == RLP_SPACE_OK && p.own_nvs && p.count == 2U);
    assert(p.data[1].offset + p.data[1].size == RLP_SPACE_NVS_OFFSET);
    assert(p.data[0].offset + p.data[0].size == p.data[1].offset && p.app_size == p.data[0].offset);
    {
        rlp_space_data_t d;
        assert(rlp_space_part(&p, 1U, &d) && d.offset == p.data[1].offset);
        assert(rlp_space_part(&p, 2U, &d) && d.offset == RLP_SPACE_NVS_OFFSET && d.size == RLP_SPACE_NVS_SIZE);
        assert(!rlp_space_part(&p, 3U, &d));
    }
    assert(rlp_space_build_table(&p, fake_md5, t));
    assert(memcmp(t + 12, "seernvs", 8) == 0 && t[2] == 1 && t[3] == 2);
    assert(memcmp(t + 7 * 32 + 12, "nvs", 4) == 0 && t[7 * 32 + 3] == 2);
    assert(memcmp(t + 7 * 32 + 4, (uint8_t[]){ 0x00, 0xB0, 0x3F, 0x00, 0x00, 0x50, 0x00, 0x00 }, 8) == 0);
    {
        uint8_t e[96];
        rlp_space_plan_t q;
        size_t n = rlp_space_encode(&p, e, sizeof(e));
        assert(n > 0U && rlp_space_decode(e, n, &q) && memcmp(&p, &q, sizeof(p)) == 0);
        e[1] = 1U; /* Read as the older form, the parts end somewhere else but stay valid */
        assert(rlp_space_decode(e, n, &q) && !q.own_nvs);
    }
    memset(&p, 0, sizeof(p));
    p.own_nvs = true;
    assert(rlp_space_plan(RLP_SPACE_NVS_OFFSET, &p) == RLP_SPACE_OK && p.own_nvs && p.app_size == RLP_SPACE_NVS_OFFSET);
    assert(rlp_space_plan(RLP_SPACE_NVS_OFFSET + 1U, &p) == RLP_SPACE_OK && !p.own_nvs && p.app_size == RLP_SPACE_SIZE);
    p = make(1, (uint32_t[]){ 0x20000U }, (bool[]){ true });
    p.own_nvs = true;
    assert(rlp_space_plan(RLP_SPACE_NVS_OFFSET - 0x20000U + 1U, &p) == RLP_SPACE_DATA_TOO_BIG);
    assert(rlp_space_build_table(&(rlp_space_plan_t){ .app_size = RLP_SPACE_SIZE }, fake_md5, t));
    assert(memcmp(t + 12, "nvs", 4) == 0);

    /* Large apps also get the launcher's space. Data and settings stay behind it. */
    memset(&p, 0, sizeof(p));
    p.wide = true;
    assert(rlp_space_plan(RLP_WIDE_SPACE, &p) == RLP_SPACE_OK && p.own_nvs && p.app_size == RLP_WIDE_SPACE);
    assert(rlp_space_plan(RLP_WIDE_SPACE + 1U, &p) == RLP_SPACE_APP_TOO_BIG);
    p = make(2, (uint32_t[]){ 0x100000U, 0x20000U }, (bool[]){ false, true });
    p.wide = true;
    assert(rlp_space_plan(0x2A0000U, &p) == RLP_SPACE_OK && p.count == 2U);
    assert(p.data[1].offset + p.data[1].size == RLP_WIDE_NVS_OFFSET);
    assert(p.app_size == p.data[0].offset + RLP_WIDE_HEAD && p.app_size >= 0x2A0000U);
    assert(rlp_space_build_table(&p, fake_md5, t));
    {
        /* No two parts overlap, none leaves the flash, and only the app reaches below 0x170000 */
        uint32_t lo[16], hi[16];
        int n = 0;
        for (; t[32 * n] == 0xAA; ++n) {
            const uint8_t *e = t + 32 * n;
            lo[n] = (uint32_t)e[4] | (uint32_t)e[5] << 8 | (uint32_t)e[6] << 16 | (uint32_t)e[7] << 24;
            hi[n] = lo[n] + ((uint32_t)e[8] | (uint32_t)e[9] << 8 | (uint32_t)e[10] << 16 | (uint32_t)e[11] << 24);
            assert(hi[n] <= 0x400000U && hi[n] > lo[n]);
            if (lo[n] > 0x10000U) assert(lo[n] >= RLP_SPACE_OFFSET);
            for (int i = 0; i < n; ++i) assert(hi[i] <= lo[n] || hi[n] <= lo[i]);
        }
        assert(n == 9); /* seernvs, phy_init, otadata, two slots, two data parts, nvs, seerfs */
    }
    {
        uint8_t e[96];
        rlp_space_plan_t q;
        size_t n = rlp_space_encode(&p, e, sizeof(e));
        assert(n > 0U && e[1] == 3U && rlp_space_decode(e, n, &q) && memcmp(&p, &q, sizeof(p)) == 0);
    }
    p = make(1, (uint32_t[]){ 0x26C000U }, (bool[]){ true }); /* Data must not reach the launcher's space */
    p.wide = true;
    assert(rlp_space_plan(0x1000U, &p) == RLP_SPACE_DATA_TOO_BIG);

    /* Huge and hostile input */
    p = make(2, (uint32_t[]){ 0xFFFFFFFFU, 0xFFFFF001U }, (bool[]){ true, true });
    assert(rlp_space_plan(1U, &p) == RLP_SPACE_DATA_TOO_BIG);
    p = make(1, (uint32_t[]){ 0x10000U }, (bool[]){ true });
    strcpy(p.data[0].label, "seerfs");
    assert(rlp_space_plan(1U, &p) == RLP_SPACE_BAD_INPUT);
    p = make(2, (uint32_t[]){ 0x10000U, 0x10000U }, (bool[]){ true, true });
    strcpy(p.data[1].label, "spiffs");
    assert(rlp_space_plan(1U, &p) == RLP_SPACE_BAD_INPUT);
    p.count = 9;
    assert(rlp_space_plan(1U, &p) == RLP_SPACE_BAD_INPUT);

    /* Stored form: round trip, and every one-byte change or cut is either refused or still valid */
    p = make(2, (uint32_t[]){ 0x20000U, 0x40000U }, (bool[]){ true, false });
    assert(rlp_space_plan(0x100000U, &p) == RLP_SPACE_OK);
    uint8_t e[80];
    size_t n = rlp_space_encode(&p, e, sizeof(e));
    rlp_space_plan_t q;
    assert(n && rlp_space_decode(e, n, &q) && memcmp(&p, &q, sizeof(p)) == 0);
    assert(rlp_space_encode(&p, e, n - 1U) == 0U);
    for (size_t i = 0; i < n; ++i) assert(!rlp_space_decode(e, i, &q));
    for (size_t i = 0; i < n; ++i) {
        for (int b = 1; b < 256; ++b) {
            e[i] ^= (uint8_t)b;
            if (rlp_space_decode(e, n, &q)) assert(rlp_space_build_table(&q, fake_md5, t));
            e[i] ^= (uint8_t)b;
        }
    }
    p.data[0].offset += 0x1000U;
    assert(!rlp_space_build_table(&p, fake_md5, t));
    puts("ALL APP SPACE LOGIC TESTS PASSED!");
    return 0;
}
