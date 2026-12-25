/* PC test of the monitor in finished apps. Without arguments: a made-up app.
 * test_monitor in.bin out.bin writes a real app with the monitor, for scripts/add_monitor.py to compare. */
#include "app_manager/app_fix_logic.h"
#include "app_manager/monitor_image.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint8_t *p; uint32_t len, cap; } out_t;

static bool store(void *user, uint32_t off, const uint8_t *data, size_t len) {
    out_t *o = user;
    assert(off == o->len && off + len <= o->cap);
    memcpy(o->p + off, data, len);
    o->len += (uint32_t)len;
    return true;
}

static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static void wr32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i)); }

static bool image_ok(const uint8_t *d, uint32_t len) {
    uint32_t at = 24U;
    uint8_t sum = 0xEFU, h[32];
    for (int i = 0; i < d[1]; ++i) {
        const uint32_t n = rd32(d + at + 4U);
        for (uint32_t k = 0; k < n; ++k) sum ^= d[at + 8U + k];
        at += 8U + n;
    }
    at |= 15U;
    if (d[at++] != sum) return false;
    if (d[23] != 1U) return at == len;
    sha256_t s;
    sha256_init(&s);
    sha256_update(&s, d, at);
    sha256_final(&s, h);
    return at + 32U == len && memcmp(h, d + at, 32) == 0;
}

static void seal(uint8_t *d, uint32_t *len) {
    uint8_t sum = 0xEFU;
    uint32_t at = 24U;
    for (int i = 0; i < d[1]; ++i) {
        const uint32_t n = rd32(d + at + 4U);
        for (uint32_t k = 0; k < n; ++k) sum ^= d[at + 8U + k];
        at += 8U + n;
    }
    while ((at & 15U) != 15U) d[at++] = 0;
    d[at++] = sum;
    sha256_t s;
    sha256_init(&s);
    sha256_update(&s, d, at);
    sha256_final(&s, d + at);
    *len = at + 32U;
}

static uint32_t s_room; /* Asked for in run() */
static rlp_fix_t f;

static rlp_mon_t run(const uint8_t *in, uint32_t len, uint32_t step, bool want, out_t *o) {
    rlp_fix_init(&f, false, store, o);
    if (want) {
        f.monitor = k_monitor_image;
        f.monitor_len = sizeof(k_monitor_image);
        f.room = s_room;
        f.touch[0] = 0x11223344U;
        f.touch[1] = 0x55667788U;
    }
    for (uint32_t at = 0; at < len; at += step) assert(rlp_fix_feed(&f, in + at, len - at < step ? len - at : step));
    assert(rlp_fix_complete(&f) && rlp_fix_finish(&f) && !f.damaged);
    rlp_fix_free(&f);
    return f.mon;
}

/* Parts: some data of n1 bytes, the interrupt table with code, and maybe one in the RTC memory */
static uint32_t make(uint8_t *d, uint32_t n1, uint32_t rtc_addr, bool rtc_first, bool odd) {
    memset(d, 0, 24);
    d[0] = 0xE9;
    d[1] = rtc_addr ? 3 : 2;
    d[23] = 1;
    uint32_t at = 24U, len;
    for (int i = 0; i < 3; ++i) {
        const int what = rtc_first ? (i + 2) % 3 : i;
        if (what == 2 && !rtc_addr) continue;
        const uint32_t n = what == 0 ? n1 : what == 1 ? 5000U : 64U;
        wr32(d + at, what == 0 ? 0x3FFB0000U : what == 1 ? 0x40080000U : rtc_addr);
        wr32(d + at + 4U, n);
        uint8_t *p = d + at + 8U;
        for (uint32_t k = 0; k < n; ++k) p[k] = (uint8_t)(k * 5U + 3U);
        if (what == 1) {
            memset(p, 0, 0x400);
            memcpy(p + 0x2C0, "\x00\xD7\x13\x05\xE4\x0A", 6);
            memcpy(p + 0x340, "\x00\xD1\x13\xC5\x91\x0A", 6);
            if (odd) p[0x39F] = 1;
        }
        at += 8U + n;
    }
    seal(d, &len);
    return len;
}

int main(int argc, char **argv) {
    static uint8_t in[20000], a[40000], b[40000];
    if (argc == 3) {
        FILE *f = fopen(argv[1], "rb");
        assert(f);
        fseek(f, 0, SEEK_END);
        const uint32_t len = (uint32_t)ftell(f);
        rewind(f);
        uint8_t *d = malloc(len);
        out_t o = { malloc(len + 8192U), 0, len + 8192U };
        assert(d && o.p && fread(d, 1, len, f) == len);
        fclose(f);
        const rlp_mon_t r = run(d, len, 1460U, true, &o);
        f = fopen(argv[2], "wb");
        assert(f && fwrite(o.p, 1, o.len, f) == o.len && fclose(f) == 0);
        printf("%d %s\n", (int)r, image_ok(o.p, o.len) ? "ok" : "BAD");
        return 0;
    }
    /* The table at every place of the buffer, in blocks of several sizes */
    for (uint32_t n1 = 4U; n1 < 4400U; n1 += 36U) {
        const uint32_t len = make(in, n1, 0U, false, false);
        out_t o = { a, 0, sizeof(a) }, p = { b, 0, sizeof(b) };
        assert(run(in, len, 1460U, true, &o) == RLP_MON_ADDED && image_ok(a, o.len) && a[1] == 3);
        assert(run(in, len, n1 % 700U + 1U, true, &p) == RLP_MON_ADDED && p.len == o.len && memcmp(a, b, o.len) == 0);
        assert(o.len - len <= rlp_fix_monitor_room(sizeof(k_monitor_image)));
        /* The last part is the monitor, with the address of the app's own handler */
        const uint8_t *m = a + 24U + 8U + n1 + 8U + 5000U;
        assert(rd32(m) == 0x400C0400U && rd32(m + 4) == sizeof(k_monitor_image));
        assert(memcmp(m + 8, k_monitor_image, 16) == 0 && rd32(m + 24) == 0x4008AC60U);
        assert(memcmp(m + 28, k_monitor_image + 20, 4) == 0 && rd32(m + 32) == 0x11223344U && rd32(m + 36) == 0x55667788U);
        assert(rd32(k_monitor_image + 24) == 0U && rd32(k_monitor_image + 28) == 0U); /* Off without the installer */
        assert(memcmp(m + 40, k_monitor_image + 32, sizeof(k_monitor_image) - 32U) == 0);
    }
    uint32_t len = make(in, 100U, 0U, false, false);
    out_t o = { a, 0, sizeof(a) };
    assert(run(in, len, 512U, false, &o) == RLP_MON_NONE && o.len == len && memcmp(in, a, len) == 0);
    len = make(in, 100U, 0U, false, true);
    o.len = 0;
    assert(run(in, len, 512U, true, &o) == RLP_MON_ODD_TABLE && image_ok(a, o.len) && a[1] == 3);
    assert(memcmp(a + 24U, in + 24U, 8U + 100U + 8U + 5000U) == 0); /* Nothing in the app was changed */
    /* RTC memory: the start of it is free for the app, the rest is not */
    len = make(in, 100U, 0x400C0000U, false, false);
    o.len = 0;
    assert(run(in, len, 512U, true, &o) == RLP_MON_ADDED && image_ok(a, o.len));
    len = make(in, 100U, 0x3FF81000U, false, false);
    o.len = 0;
    assert(run(in, len, 512U, true, &o) == RLP_MON_CONFLICT);
    /* RTC slow memory: the same, the other way round */
    len = make(in, 100U, 0x50000200U, false, false);
    o.len = 0;
    assert(run(in, len, 512U, true, &o) == RLP_MON_ADDED && image_ok(a, o.len));
    len = make(in, 100U, 0x50000FE0U, false, false);
    o.len = 0;
    assert(run(in, len, 512U, true, &o) == RLP_MON_CONFLICT);
    len = make(in, 100U, 0x3FF81000U, true, false);
    o.len = 0;
    assert(run(in, len, 512U, true, &o) == RLP_MON_ODD_TABLE && image_ok(a, o.len));
    /* Room behind the code: its part gets longer, the rest moves, and the image stays whole */
    for (uint32_t n1 = 4U; n1 < 4400U; n1 += 36U) {
        for (int last = 0; last < 2; ++last) {
            /* The code before the interrupt table, or as the last part */
            len = make(in, last ? 100U : n1, last ? 0x400D0020U : 0U, false, false);
            if (!last) {
                wr32(in + 24U, 0x400D0020U);
                seal(in, &len);
            }
            const uint32_t code_at = last ? 24U + 8U + 100U + 8U + 5000U : 24U, code = last ? 64U : n1;
            s_room = 5792U;
            o.len = 0;
            assert(run(in, len, n1 % 700U + 1U, true, &o) == RLP_MON_ADDED && image_ok(a, o.len));
            const uint32_t end = 0x400D0020U + code;
            assert(f.room_addr >= end && f.room_addr < end + 16U && f.room_addr % 16U == 0U);
            assert(f.room_at == code_at + 8U + (f.room_addr - 0x400D0020U));
            assert(rd32(a + code_at + 4U) == f.room_addr - 0x400D0020U + s_room);
            assert(memcmp(a + code_at + 8U, in + code_at + 8U, code) == 0);
            for (uint32_t i = f.room_at; i < f.room_at + s_room; ++i) assert(a[i] == 0xFFU);
            const uint32_t moved = f.room_at + s_room - (code_at + 8U + code);
            if (!last) {
                assert(memcmp(a + 24U + 8U + n1 + moved, in + 24U + 8U + n1, 8U) == 0);
                /* The jumps are at the new place of the table */
                assert(memcmp(a + 24U + 16U + n1 + moved + 0x380U, "\x00\xEB\x03\x17\xE0\x02", 6) == 0);
            }
        }
    }
    /* No code in flash: no room. Another mapped part behind the code: not possible */
    len = make(in, 100U, 0U, false, false);
    o.len = 0;
    assert(run(in, len, 512U, true, &o) == RLP_MON_ADDED && f.room_at == 0U && image_ok(a, o.len));
    len = make(in, 100U, 0x3F400020U, false, false);
    wr32(in + 24U, 0x400D0020U);
    seal(in, &len);
    o.len = 0;
    assert(run(in, len, 512U, true, &o) == RLP_MON_CONFLICT);
    s_room = 0;
    puts("monitor: all tests passed");
    return 0;
}
