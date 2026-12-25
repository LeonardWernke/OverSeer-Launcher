#pragma once
/* Control without a touch screen: which button on the screen comes next, and what a press of the
 * BOOT button means. No LVGL and no ESP-IDF, so this is tested on the PC. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { int16_t x, y, w, h; } rlp_pad_spot_t; /* The middle and the size of something that can be pressed */

typedef enum { RLP_PAD_LEFT = 0, RLP_PAD_RIGHT, RLP_PAD_UP, RLP_PAD_DOWN } rlp_pad_dir_t;

/* Reading order: rows from top to bottom, each from left to right. */
void   rlp_pad_sort(rlp_pad_spot_t *s, size_t n);
/* The spot closest to a position. n must not be 0. */
size_t rlp_pad_nearest(const rlp_pad_spot_t *s, size_t n, rlp_pad_spot_t at);
/* The next spot in a direction, or cur if there is none. */
size_t rlp_pad_move(const rlp_pad_spot_t *s, size_t n, size_t cur, rlp_pad_dir_t dir);

#define RLP_PAD_HOLD_MS  600U
#define RLP_PAD_BACK_MS 2500U
#define RLP_PAD_CAL_MS  8000U
typedef enum { RLP_PAD_NOTHING = 0, RLP_PAD_NEXT, RLP_PAD_PRESS, RLP_PAD_BACK, RLP_PAD_CAL } rlp_pad_act_t;
typedef struct {
    bool     down, spent, all; /* spent: next, press and back are over. all: the calibration, too */
    uint32_t since;
} rlp_pad_btn_t;
/* One button: short is next, hold and let go presses, hold longer goes back, hold very long calibrates the touch
 * screen. With other ways to move (at_once), a press counts at once and nothing else happens. */
rlp_pad_act_t rlp_pad_button(rlp_pad_btn_t *b, bool down, uint32_t now, bool at_once);
/* Letting go now would press. */
bool rlp_pad_armed(const rlp_pad_btn_t *b, uint32_t now);

/* A finger that shakes or brushes the screen: a touch counts after 200 ms, short gaps do not end it, and the next one
 * has to wait a little. */
typedef struct {
    bool     raw, out;
    uint32_t at, off;
} rlp_pad_steady_t;
bool rlp_pad_steady(rlp_pad_steady_t *s, bool down, uint32_t now);
