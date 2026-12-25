/* monitor/touch_chip.h against the ways in which the usual libraries read the touch chip */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "touch_chip.h"

static touch_chip_t c;
static uint32_t line; /* What the chip puts out */

static void begin(void) {
    touch_select(&c);
    line = 0;
}

static uint32_t transfer(uint32_t v, int bits) {
    uint32_t in = 0;
    for (int i = bits - 1; i >= 0; --i) {
        in = in << 1 | line;
        touch_rise(&c, (v >> i) & 1U);
        line = touch_fall(&c);
    }
    return in;
}
static uint32_t t8(uint32_t v) { return transfer(v, 8); }
static uint32_t t16(uint32_t v) { return transfer(v, 16); }

/* TFT_eSPI, Extensions/Touch.cpp */
static uint32_t espi_z(void) {
    begin();
    int tz = 0xFFF;
    t8(0xb0);
    tz += (int)(t16(0xc0) >> 3);
    tz -= (int)(t16(0x00) >> 3);
    return tz == 4095 ? 0U : (uint32_t)tz;
}
static void espi_xy(uint32_t *x, uint32_t *y) {
    begin();
    t8(0xd0);
    t8(0);
    t8(0xd0);
    t8(0);
    t8(0xd0);
    uint32_t tmp = t8(0);
    tmp = tmp << 5;
    tmp |= 0x1f & (t8(0x90) >> 3);
    *x = tmp;
    t8(0);
    t8(0x90);
    t8(0);
    t8(0x90);
    tmp = t8(0);
    tmp = tmp << 5;
    tmp |= 0x1f & (t8(0) >> 3);
    *y = tmp;
}

/* XPT2046_Touchscreen: 0x91 asks for y, and the answer comes with the next command */
static int paul(uint32_t *x, uint32_t *y) {
    begin();
    t8(0xB1);
    const int z1 = (int)(t16(0xC1) >> 3);
    const int z = z1 + 4095 - (int)(t16(0x91) >> 3);
    if (z >= 300) {
        t16(0x91);
        *y = t16(0xD1) >> 3;
        *x = t16(0x91) >> 3;
        assert(*y == t16(0xD1) >> 3);
        assert(*x == t16(0x91) >> 3);
    }
    t16(0xD0);
    t16(0);
    return z;
}

/* The launcher and LovyanGFX: one long transfer, a command every second byte */
static void burst(uint32_t v[4]) {
    static const uint8_t tx[11] = { 0x91, 0, 0xD1, 0, 0xB1, 0, 0xC1, 0, 0x80, 0, 0 };
    uint8_t rx[11];
    begin();
    for (int i = 0; i < 11; ++i) rx[i] = (uint8_t)t8(tx[i]);
    for (int i = 0; i < 4; ++i) v[i] = ((uint32_t)rx[i * 2 + 1] << 8 | rx[i * 2 + 2]) >> 3;
}

static void all(uint32_t x, uint32_t y, int down) {
    memset(&c, 0, sizeof(c));
    touch_put(&c, x, y, (uint32_t)down);
    const uint32_t want = down ? 4095U + TOUCH_Z1_DOWN - TOUCH_Z2_DOWN : 0U;
    assert(espi_z() == want && (!down || want > 600U));
    uint32_t a = 0, b = 0;
    espi_xy(&a, &b);
    assert(a == x && b == y);
    a = b = 0;
    assert(paul(&a, &b) == (int)want);
    if (down) assert(a == x && b == y);
    uint32_t v[4];
    burst(v);
    assert(v[0] == y && v[1] == x && v[2] == (down ? TOUCH_Z1_DOWN : 0U) && v[3] == (down ? TOUCH_Z2_DOWN : TOUCH_Z2_UP));
}

int main(void) {
    for (uint32_t x = 0; x < 4096U; x += 13U)
        for (uint32_t y = 0; y < 4096U; y += 31U) all(x, y, (int)((x + y) & 1U));
    all(4095, 4095, 1);
    puts("PASS touch chip");
    return 0;
}
