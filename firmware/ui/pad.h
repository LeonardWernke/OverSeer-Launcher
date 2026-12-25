#pragma once
/* Control without a touch screen. A frame shows what is selected, and a press works like a finger there.
 *   No touch chip: BOOT short = next, BOOT held = press.
 *   T-Deck, also with touch: the trackball moves the frame and presses, the keyboard types.
 * UI task only. */
#include <stdbool.h>
#include <stdint.h>

void rlp_pad_init(void);
void rlp_pad_poll(void);
/* True while a press goes on, with its position */
bool rlp_pad_pointer(int16_t *x, int16_t *y);
bool rlp_pad_is_down(void);
/* The BOOT button moves and presses. So it does not switch the display off or start the calibration. */
bool rlp_pad_has_button(void);
/* Tells how it works, on boards without touch */
void rlp_pad_hint(void);
