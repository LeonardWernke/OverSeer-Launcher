#pragma once
/* Control without a touch screen. A frame shows what is selected, and a press works like a finger there.
 *   BOOT short = next, hold = press, hold longer = back, hold 8 s = calibrate the touch screen.
 *   With touch, a short BOOT switches the display off until somebody holds BOOT: that brings the frame, a finger
 *   removes it. In Recovery, without a touch chip and with "BOOT button: Control" the frame is always there.
 *   T-Deck: the trackball moves the frame and presses, the keyboard types.
 * UI task only. */
#include <stdbool.h>
#include <stdint.h>

void rlp_pad_init(bool touch_ok);
void rlp_pad_poll(void);
/* True while a press goes on, with its position */
bool rlp_pad_pointer(int16_t *x, int16_t *y);
bool rlp_pad_is_down(void);
/* BOOT is down for something else: nothing happens until it is released. */
void rlp_pad_swallow(void);
void rlp_pad_panel_touched(void);
/* Tells how it works where BOOT is the way to control */
void rlp_pad_hint(void);
