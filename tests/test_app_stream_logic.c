#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_manager/app_stream_logic.h"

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

static uint32_t build_app(uint8_t *dst, uint16_t chip_id, uint8_t seg_count,
                          const uint32_t *seg_lens, uint8_t hash_appended,
                          const char *name, const char *ver) {
    memset(dst, 0, RLP_STR_HDR_MIN_LEN);
    dst[0] = RLP_STR_IMG_MAGIC;
    dst[1] = seg_count;
    put_le16(dst + 12U, chip_id);
    dst[23] = hash_appended;
    put_le32(dst + 24U + 4U, seg_lens[0]);
    put_le32(dst + RLP_STR_APP_DESC_OFF, RLP_STR_APP_DESC_MAGIC);
    if (ver) memcpy(dst + RLP_STR_APP_DESC_OFF + 16U, ver, strlen(ver));
    if (name) memcpy(dst + RLP_STR_APP_DESC_OFF + 48U, name, strlen(name));

    uint32_t pos = 24U;
    for (uint8_t s = 0; s < seg_count; ++s) {
        if (s > 0U) put_le32(dst + pos + 4U, seg_lens[s]);
        pos += 8U;
        uint32_t fill_start = (s == 0U) ? 256U : 0U;
        for (uint32_t i = fill_start; i < seg_lens[s]; ++i) {
            dst[pos + i] = (uint8_t)((s * 31U + i) & 0xFFU);
        }
        pos += seg_lens[s];
    }
    uint32_t rem = (pos + 1U) % 16U;
    uint32_t pad = rem ? (16U - rem) : 0U;
    dst[pos] = 0xAAU;
    for (uint32_t i = 0; i < pad; ++i) dst[pos + 1U + i] = 0x00U;
    pos += 1U + pad;
    if (hash_appended == 1U) {
        for (uint32_t i = 0; i < 32U; ++i) dst[pos + i] = (uint8_t)(0xA0U + i);
        pos += 32U;
    }
    return pos;
}

static void put_part(uint8_t *img, uint32_t idx, uint8_t type, uint8_t subtype,
                     uint32_t off, uint32_t size, const char *label) {
    uint8_t *p = img + RLP_STR_PART_TABLE_OFF + idx * RLP_STR_PART_ENTRY_SIZE;
    memset(p, 0, RLP_STR_PART_ENTRY_SIZE);
    p[0] = 0xAAU;
    p[1] = 0x50U;
    p[2] = type;
    p[3] = subtype;
    put_le32(p + 4U, off);
    put_le32(p + 8U, size);
    if (label) {
        size_t n = strlen(label);
        if (n > 16U) n = 16U;
        memcpy(p + 12U, label, n);
    }
}

typedef struct {
    bool             got_hdr;
    bool             got_done;
    rlp_str_header_t hdr;
    uint8_t         *app_buf;
    size_t           app_cap;
    uint32_t         app_len;
    uint8_t         *data_buf[RLP_SPACE_MAX_DATA];
    size_t           data_cap[RLP_SPACE_MAX_DATA];
    uint32_t         data_len[RLP_SPACE_MAX_DATA];
    bool             abort_on_hdr;
    bool             abort_on_app;
} cap_t;

static bool on_hdr(void *u, const rlp_str_header_t *h) {
    cap_t *c = (cap_t *)u;
    if (c->abort_on_hdr) return false;
    c->got_hdr = true;
    c->hdr = *h;
    return true;
}

static bool on_app(void *u, uint32_t off, const uint8_t *d, size_t n) {
    cap_t *c = (cap_t *)u;
    if (c->abort_on_app) return false;
    assert(off == c->app_len);
    assert(off + n <= c->app_cap);
    memcpy(c->app_buf + off, d, n);
    c->app_len += (uint32_t)n;
    return true;
}

static bool on_data(void *u, uint8_t idx, uint32_t off, const uint8_t *d, size_t n) {
    cap_t *c = (cap_t *)u;
    assert(idx < RLP_SPACE_MAX_DATA);
    assert(off == c->data_len[idx]);
    assert(off + n <= c->data_cap[idx]);
    memcpy(c->data_buf[idx] + off, d, n);
    c->data_len[idx] += (uint32_t)n;
    return true;
}

static bool on_done(void *u, uint32_t app_len, const uint32_t dl[RLP_SPACE_MAX_DATA]) {
    cap_t *c = (cap_t *)u;
    c->got_done = true;
    assert(app_len == c->app_len);
    for (unsigned i = 0; i < RLP_SPACE_MAX_DATA; ++i) assert(dl[i] == c->data_len[i]);
    return true;
}

static rlp_str_err_t run_stream(const uint8_t *src, size_t src_len, size_t chunk, cap_t *cap) {
    rlp_str_cbs_t cbs = { on_hdr, on_app, on_data, on_done };
    rlp_stream_t *s = (rlp_stream_t *)malloc(sizeof(*s));
    assert(s != NULL);
    rlp_stream_init(s, &cbs, cap);
    rlp_str_err_t err = RLP_STR_OK;
    for (size_t off = 0; off < src_len; off += chunk) {
        size_t n = (src_len - off < chunk) ? (src_len - off) : chunk;
        err = rlp_stream_feed(s, src + off, n);
        if (err != RLP_STR_OK) break;
    }
    if (err == RLP_STR_OK) err = rlp_stream_finish(s);
    free(s);
    return err;
}

static void test_plain_images(void) {
    const size_t chunks[] = { 1U, 7U, 4096U };
    uint8_t *img = (uint8_t *)calloc(1, 8192U);
    uint8_t *out = (uint8_t *)calloc(1, 8192U);
    assert(img && out);

    uint32_t segs[3] = { 260U, 0U, 513U };
    uint32_t app_len = build_app(img, RLP_STR_CHIP, 3U, segs, 1U, "plain_test", "1.2.3");

    for (size_t i = 0; i < 3U; ++i) {
        cap_t cap;
        memset(&cap, 0, sizeof(cap));
        cap.app_buf = out;
        cap.app_cap = 8192U;
        assert(run_stream(img, app_len, chunks[i], &cap) == RLP_STR_OK);
        assert(cap.got_hdr && cap.got_done);
        assert(cap.hdr.kind == RLP_STR_KIND_PLAIN);
        assert(strcmp(cap.hdr.app_name, "plain_test") == 0);
        assert(strcmp(cap.hdr.app_version, "1.2.3") == 0);
        assert(cap.hdr.hash_appended);
        assert(cap.hdr.data_count == 0U);
        assert(cap.app_len == app_len);
        assert(memcmp(out, img, app_len) == 0);
    }

    /* Without appended hash, exact boundary (24+8+271=303, +1=304 pad 0). */
    uint32_t seg1[1] = { 271U };
    uint32_t len_nh = build_app(img, RLP_STR_CHIP, 1U, seg1, 0U, "nohash", "0.1");
    assert(len_nh == 304U);
    for (size_t i = 0; i < 3U; ++i) {
        cap_t cap;
        memset(&cap, 0, sizeof(cap));
        cap.app_buf = out;
        cap.app_cap = 8192U;
        assert(run_stream(img, len_nh, chunks[i], &cap) == RLP_STR_OK);
        assert(!cap.hdr.hash_appended);
        assert(cap.app_len == len_nh);
        assert(memcmp(out, img, len_nh) == 0);
    }

    /* Truncated by 1 byte must fail. */
    cap_t cap;
    memset(&cap, 0, sizeof(cap));
    cap.app_buf = out;
    cap.app_cap = 8192U;
    assert(run_stream(img, len_nh - 1U, 7U, &cap) == RLP_STR_ERR_TRUNCATED);

    /* Wrong chip -> WRONG_CHIP. */
    build_app(img, 0x0009U, 1U, seg1, 0U, "s3", "1.0");
    memset(&cap, 0, sizeof(cap));
    cap.app_buf = out;
    cap.app_cap = 8192U;
    assert(run_stream(img, len_nh, 7U, &cap) == RLP_STR_ERR_WRONG_CHIP);

    free(img);
    free(out);
}

static void test_full_flash(void) {
    const size_t chunks[] = { 1U, 7U, 4096U };
    const size_t img_sz = 0x20000U;
    uint8_t *img = (uint8_t *)malloc(img_sz);
    uint8_t *app_out = (uint8_t *)malloc(0x8000U);
    uint8_t *d0 = (uint8_t *)malloc(0x4000U);
    uint8_t *d1 = (uint8_t *)malloc(0x4000U);
    uint8_t *d2 = (uint8_t *)malloc(0x4000U);
    assert(img && app_out && d0 && d1 && d2);

    /* Full-flash with factory + ota_0 (must choose factory) and 3 unsorted data partitions
       where the last one starts beyond EOF. */
    memset(img, 0xFF, img_sz);
    img[0] = 0xE9U; /* Bootloader-like first byte without app desc magic at 32 */
    put_part(img, 0U, 0x01U, 0x02U, 0x9000U, 0x5000U, "nvs");
    put_part(img, 1U, 0x00U, 0x10U, 0x10000U, 0x4000U, "ota_0");
    put_part(img, 2U, 0x00U, 0x00U, 0x14000U, 0x4000U, "factory");
    put_part(img, 3U, 0x01U, 0x83U, 0x1C000U, 0x4000U, "littlefs");
    put_part(img, 4U, 0x01U, 0x82U, 0x18000U, 0x4000U, "spiffs");
    put_part(img, 5U, 0x01U, 0x81U, 0x28000U, 0x4000U, "fat");
    uint8_t *md5 = img + RLP_STR_PART_TABLE_OFF + 6U * 32U;
    md5[0] = 0xEBU; md5[1] = 0xEBU;

    uint32_t s_ota[1] = { 260U };
    uint32_t s_fac[2] = { 300U, 129U };
    build_app(img + 0x10000U, RLP_STR_CHIP, 1U, s_ota, 0U, "ota_app", "0.1");
    uint32_t fac_len = build_app(img + 0x14000U, RLP_STR_CHIP, 2U, s_fac, 1U, "fac_app", "2.0");
    for (size_t i = 0; i < 0x4000U; ++i) {
        img[0x18000U + i] = (uint8_t)(i & 0xFFU);
        img[0x1C000U + i] = (uint8_t)((i * 3U) & 0xFFU);
    }

    for (size_t i = 0; i < 3U; ++i) {
        cap_t cap;
        memset(&cap, 0, sizeof(cap));
        cap.app_buf = app_out; cap.app_cap = 0x8000U;
        cap.data_buf[0] = d0; cap.data_cap[0] = 0x4000U;
        cap.data_buf[1] = d1; cap.data_cap[1] = 0x4000U;
        cap.data_buf[2] = d2; cap.data_cap[2] = 0x4000U;
        assert(run_stream(img, img_sz, chunks[i], &cap) == RLP_STR_OK);
        assert(cap.hdr.kind == RLP_STR_KIND_FULL_FLASH);
        assert(strcmp(cap.hdr.app_name, "fac_app") == 0);
        assert(cap.hdr.data_count == 3U);
        assert(cap.hdr.data[0].subtype == 0x82U);
        assert(cap.hdr.data[1].subtype == 0x83U);
        assert(cap.hdr.data[2].subtype == 0x81U);
        assert(cap.app_len == fac_len);
        assert(memcmp(app_out, img + 0x14000U, fac_len) == 0);
        assert(cap.data_len[0] == 0x4000U);
        assert(cap.data_len[1] == 0x4000U);
        assert(cap.data_len[2] == 0U); /* Beyond EOF */
        assert(memcmp(d0, img + 0x18000U, 0x4000U) == 0);
        assert(memcmp(d1, img + 0x1C000U, 0x4000U) == 0);
    }

    /* Truncated mid-data partition must still succeed. */
    cap_t cap;
    memset(&cap, 0, sizeof(cap));
    cap.app_buf = app_out; cap.app_cap = 0x8000U;
    cap.data_buf[0] = d0; cap.data_cap[0] = 0x4000U;
    assert(run_stream(img, 0x18500U, 7U, &cap) == RLP_STR_OK);
    assert(cap.data_len[0] == 0x500U);
    assert(cap.data_len[1] == 0U);

    /* Full-flash without any data partitions. */
    memset(img, 0xFF, img_sz);
    put_part(img, 0U, 0x00U, 0x10U, 0x10000U, 0x4000U, "ota_0");
    uint32_t ota_len = build_app(img + 0x10000U, RLP_STR_CHIP, 1U, s_ota, 1U, "only_app", "1.0");
    memset(&cap, 0, sizeof(cap));
    cap.app_buf = app_out; cap.app_cap = 0x8000U;
    assert(run_stream(img, 0x14000U, 7U, &cap) == RLP_STR_OK);
    assert(cap.hdr.data_count == 0U);
    assert(cap.app_len == ota_len);

    free(img); free(app_out); free(d0); free(d1); free(d2);
}

/* The file that app_install.c writes from an installed app: no bootloader, data partitions without
   content behind the end of the file. */
static void test_kept_copy(void) {
    static uint8_t img[0x18000];
    static uint8_t app_out[0x8000];
    uint32_t seg[2] = { 300U, 129U };
    for (int kept = 0; kept < 2; ++kept) {
        memset(img, 0xFF, sizeof(img));
        const uint32_t len = build_app(img + 0x10000U, RLP_STR_CHIP, 2U, seg, 1U, "app", "2.0");
        put_part(img, 0U, 0x00U, 0x00U, 0x10000U, 0x1000U, kept ? RLP_STR_KEPT_LABEL : "factory");
        put_part(img, 1U, 0x01U, 0x82U, 0x11000U, 0x40000U, "spiffs");
        cap_t cap;
        memset(&cap, 0, sizeof(cap));
        cap.app_buf = app_out; cap.app_cap = sizeof(app_out);
        assert(run_stream(img, 0x10000U + len, 4096U, &cap) == RLP_STR_OK);
        assert(cap.hdr.kept == (kept == 1));
        assert(cap.hdr.data_count == 1U && cap.hdr.data[0].size == 0x40000U);
        assert(memcmp(app_out, img + 0x10000U, len) == 0);
    }
}

static void test_malformed(void) {
    uint8_t *buf = (uint8_t *)malloc(0x18000U);
    uint8_t *out = (uint8_t *)malloc(0x4000U);
    assert(buf && out);
    cap_t cap;

    /* Small garbage. */
    memset(buf, 0x42, 500U);
    memset(&cap, 0, sizeof(cap));
    cap.app_buf = out; cap.app_cap = 0x4000U;
    assert(run_stream(buf, 500U, 7U, &cap) == RLP_STR_ERR_NOT_APP);

    /* Large garbage (no table). */
    memset(buf, 0x42, 0x10000U);
    assert(run_stream(buf, 0x10000U, 4096U, &cap) == RLP_STR_ERR_NOT_APP);

    /* Table with no app. */
    memset(buf, 0xFF, 0x10000U);
    put_part(buf, 0U, 0x01U, 0x82U, 0x10000U, 0x4000U, "spiffs");
    assert(run_stream(buf, 0x10000U, 7U, &cap) == RLP_STR_ERR_NO_APP);

    /* Table with overlapping data before app. */
    memset(buf, 0xFF, 0x18000U);
    put_part(buf, 0U, 0x00U, 0x00U, 0x10000U, 0x4000U, "factory");
    put_part(buf, 1U, 0x01U, 0x82U, 0x12000U, 0x4000U, "spiffs");
    assert(run_stream(buf, 0x18000U, 7U, &cap) == RLP_STR_ERR_BAD_TABLE);

    /* Overflow seg_len. */
    memset(buf, 0xFF, 0x18000U);
    put_part(buf, 0U, 0x00U, 0x00U, 0x10000U, 0x4000U, "factory");
    uint32_t ok_s[1] = { 260U };
    build_app(buf + 0x10000U, RLP_STR_CHIP, 1U, ok_s, 0U, "bad", "1.0");
    put_le32(buf + 0x10000U + 24U + 4U, 0xFFFFFFF0U);
    assert(run_stream(buf, 0x18000U, 7U, &cap) == RLP_STR_ERR_DAMAGED);

    /* Abort from callback. */
    build_app(buf, RLP_STR_CHIP, 1U, ok_s, 0U, "ok", "1.0");
    memset(&cap, 0, sizeof(cap));
    cap.app_buf = out; cap.app_cap = 0x4000U;
    cap.abort_on_hdr = true;
    assert(run_stream(buf, 512U, 7U, &cap) == RLP_STR_ERR_ABORTED);

    memset(&cap, 0, sizeof(cap));
    cap.app_buf = out; cap.app_cap = 0x4000U;
    cap.abort_on_app = true;
    assert(run_stream(buf, 512U, 7U, &cap) == RLP_STR_ERR_ABORTED);

    assert(rlp_stream_err_str(RLP_STR_OK) != NULL);
    free(buf);
    free(out);
}

int main(void) {
    test_plain_images();
    test_full_flash();
    test_kept_copy();
    test_malformed();
    printf("ALL APP STREAM LOGIC TESTS PASSED!\n");
    return 0;
}
