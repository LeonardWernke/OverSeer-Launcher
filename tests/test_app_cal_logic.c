/* PC test. With arguments: test_app_cal data.bin out.bin adds the file to a real data partition. */
#include "app_manager/app_cal_logic.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint8_t *p; uint32_t len; int writes_left; } mem_t;

static bool rd(void *u, uint32_t off, void *b, size_t n) {
    mem_t *m = u;
    assert(off + n <= m->len);
    memcpy(b, m->p + off, n);
    return true;
}

static bool wr(void *u, uint32_t off, const void *b, size_t n) {
    mem_t *m = u;
    assert(off >= 4096U && off + n <= m->len);
    if (m->writes_left-- == 0) return false;
    memcpy(m->p + off, b, n);
    return true;
}

#define SIZE (4096U + 100U * 512U)
static uint8_t img[SIZE];

/* 100 sectors: boot, two tables of 1, folder table of 1 (16 entries), 96 clusters */
static void make(uint32_t used) {
    memset(img, 0, SIZE);
    uint8_t *b = img + 4096;
    const uint8_t boot[] = { 0, 2, 1, 1, 0, 2, 16, 0, 100, 0, 0xF8, 1, 0 };
    memcpy(b + 11, boot, sizeof(boot));
    b[510] = 0x55;
    b[511] = 0xAA;
    for (int k = 1; k <= 2; ++k) {
        uint8_t *f = b + 512 * k;
        f[0] = 0xF8; f[1] = 0xFF; f[2] = 0xFF;
        f[3] = 0xFF; f[4] = 0x0F; /* Cluster 2 is the folder */
    }
    memcpy(b + 3 * 512, "SETTINGS   \x10", 12);
    b[3 * 512 + 26] = 2;
    for (uint32_t i = 0; i < used; ++i) memcpy(b + 4 * 512 + i * 32, "OTHER   TXT ", 12);
}

/* The same way as measured() in monitor.c */
static int raw(uint32_t how, int at) { return (int)(how & 0xFFFU) + (((int32_t)how >> 16) * at >> 8); }

/* A place in the launcher's wide picture must give the raw values that rlp_touch_read() turns into that place */
static void touch(void) {
    static const uint16_t cal[4] = { 300, 3900, 420, 3700 };
    for (int k = 0; k < 16; ++k) {
        const bool ix = k & 1, iy = k & 2, swap = k & 4, flip = k & 8;
        uint32_t w[2];
        assert(rlp_cal_touch(cal, ix, iy, swap, flip, w) && (w[0] >> 15 & 1U) == swap);
        for (int x = 0; x < 320; x += 7) {
            for (int y = 0; y < 240; y += 5) {
                const int row = flip ? 319 - x : x, col = flip ? 239 - y : y;
                const int a = raw(w[0], row), b = raw(w[1], col);
                assert(a >= 0 && a <= 4095 && b >= 0 && b <= 4095);
                int gx = (a - cal[0]) * 320 / (cal[1] - cal[0]), gy = (b - cal[2]) * 240 / (cal[3] - cal[2]);
                if (ix) gx = 319 - gx;
                if (iy) gy = 239 - gy;
                assert(abs(gx - x) <= 2 && abs(gy - y) <= 2);
            }
        }
    }
    static const uint16_t bad[3][4] = { { 0, 100, 300, 3900 }, { 300, 3900, 3900, 300 }, { 300, 5000, 300, 3900 } };
    uint32_t w[2];
    for (int i = 0; i < 3; ++i) assert(!rlp_cal_touch(bad[i], false, false, false, false, w));
}

int main(int argc, char **argv) {
    touch();
    const uint16_t cal[4] = { 316, 3553, 217, 3625 };
    char t[96];
    const size_t n = rlp_cal_text(cal, t, sizeof(t));
    assert(n > 0 && strcmp(t, "enabled=1\nxMin=12\nxMax=212\nyMin=24\nyMax=277\n") == 0);
    assert(rlp_cal_text((const uint16_t[4]){ 300, 200, 0, 4000 }, t, sizeof(t)) == 0);
    assert(rlp_cal_text((const uint16_t[4]){ 300, 900, 0, 4000 }, t, sizeof(t)) == 0);
    assert(rlp_cal_text(cal, t, 20) == 0);
    assert(rlp_cal_text(cal, t, sizeof(t)) == n);

    if (argc > 2) {
        FILE *fp = fopen(argv[1], "rb");
        static uint8_t d[4U << 20];
        mem_t m = { d, (uint32_t)fread(d, 1, sizeof(d), fp), -1 };
        fclose(fp);
        const rlp_cal_io_t io = { rd, wr, &m, m.len };
        const int r = rlp_cal_add(&io, t, n), again = rlp_cal_add(&io, t, n);
        printf("result %d, again %d\n", r, again);
        fp = fopen(argv[2], "wb");
        fwrite(d, 1, m.len, fp);
        fclose(fp);
        return r != RLP_CAL_OK || again != RLP_CAL_EXISTS;
    }

    mem_t m = { img, SIZE, -1 };
    const rlp_cal_io_t io = { rd, wr, &m, SIZE };
    for (uint32_t used = 0; used <= 16U; ++used) { /* Also across the end of the folder */
        make(used);
        m.writes_left = -1;
        assert(rlp_cal_add(&io, t, n) == RLP_CAL_OK);
        assert(memcmp(img + 4096 + 512, img + 4096 + 1024, 512) == 0);
        assert(memcmp(img + 4096 + 5 * 512, t, n) == 0);
        assert(rlp_cal_add(&io, t, n) == RLP_CAL_EXISTS);
        for (int k = 0; k < 30; ++k) { /* A failed write is reported */
            make(used);
            m.writes_left = k;
            const rlp_cal_err_t r = rlp_cal_add(&io, t, n);
            assert(m.writes_left < 0 ? r == RLP_CAL_IO : r == RLP_CAL_OK);
        }
    }
    m.writes_left = -1;
    make(3);
    for (uint32_t i = 0; i < 512; ++i) img[4096 + 512 + i] = img[4096 + 1024 + i] = 0xFF;
    assert(rlp_cal_add(&io, t, n) == RLP_CAL_FULL);
    make(3);
    img[4096 + 510] = 0;
    assert(rlp_cal_add(&io, t, n) == RLP_CAL_NOT_FAT);
    srand(1);
    for (int k = 0; k < 20000; ++k) { /* Damaged file systems never reach outside the partition */
        make((uint32_t)rand() % 17U);
        for (int j = 0; j < 4; ++j) img[4096 + (rand() % 2 ? rand() % 40 : rand() % 2560)] = (uint8_t)rand();
        (void)rlp_cal_add(&io, t, n);
    }
    printf("PASS app calibration logic\n");
    return 0;
}
