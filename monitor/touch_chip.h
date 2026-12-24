/*
 * Plays the touch chip of the board (XPT2046) towards the app, bit by bit. No hardware in here: tests/test_touch_chip.c
 * runs it on a PC against the ways in which the usual libraries read the chip.
 *
 * The app sends 8 bits: 1, channel (3), mode, reference, power (2). One clock later 12 bits come back, highest
 * first. The next command may already run meanwhile. The app takes a bit at the rising edge of the clock, and
 * the chip puts out the next one at the falling edge.
 */
#pragma once
#include <stdint.h>

#define TOUCH_Y  1U /* Channels */
#define TOUCH_Z1 3U
#define TOUCH_Z2 4U
#define TOUCH_X  5U

/* What the libraries take for a firm finger: 4095 + z1 - z2 is far above their limits, and 0 without one */
#define TOUCH_Z1_DOWN 800U
#define TOUCH_Z2_DOWN 2700U
#define TOUCH_Z2_UP   4095U

typedef struct {
    uint16_t value[8];  /* 0 to 4095, by channel */
    uint32_t cmd, got;  /* The command that comes in, and its bits so far */
    uint32_t out;       /* What still goes out, highest of 13 bits next */
} touch_chip_t;

static inline void touch_put(touch_chip_t *t, uint32_t x, uint32_t y, uint32_t down) {
    t->value[TOUCH_X] = (uint16_t)x;
    t->value[TOUCH_Y] = (uint16_t)y;
    t->value[TOUCH_Z1] = down ? TOUCH_Z1_DOWN : 0U;
    t->value[TOUCH_Z2] = down ? TOUCH_Z2_DOWN : TOUCH_Z2_UP;
}

/* At each start of a transfer (the chip gets selected) */
static inline void touch_select(touch_chip_t *t) {
    t->cmd = t->got = 0;
    t->out = 0;
}

/* Clock goes up: the chip takes a bit */
static inline void touch_rise(touch_chip_t *t, uint32_t bit) {
    if (t->got == 0U && !bit) return; /* A command begins with 1 */
    t->cmd = t->cmd << 1 | bit;
    if (++t->got < 8U) return;
    const uint32_t v = t->value[(t->cmd >> 4) & 7U];
    t->out = t->cmd & 8U ? v & 0xFF0U : v; /* With this bit only 8 bits are measured */
    t->out |= 0x80000000U;                 /* Fresh: the next falling edge puts out the empty bit */
    t->got = 0;
}

/* Clock goes down: the bit that the chip puts out now */
static inline uint32_t touch_fall(touch_chip_t *t) {
    if (t->out & 0x80000000U) {
        t->out &= 0xFFFU;
        return 0U;
    }
    const uint32_t bit = (t->out >> 11) & 1U;
    t->out = (t->out << 1) & 0xFFFU;
    return bit;
}
