#pragma once
/*
 * Live screen: the web page sees OverSeer's own screen and can use it with mouse and keyboard.
 *
 * Only LVGL's drawing is sent, in bands, and only what changed. The band is drawn once more for it, so no
 * second copy of the picture is needed. While an app runs, OverSeer does not, and neither does this.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "board.h"
#if !RLP_HEADLESS
#include "lvgl.h"
#endif

typedef enum { RLP_LIVE_OFF = 0, RLP_LIVE_VIEW, RLP_LIVE_CONTROL } rlp_live_mode_t; /* RLP_PREF_LIVE */
typedef enum {
    RLP_LIVE_ON = 0,
    RLP_LIVE_ASLEEP,
    RLP_LIVE_PRIVATE, /* A password is being typed, or a self-destruct screen is open */
    RLP_LIVE_BUSY,    /* No answer from the user interface */
} rlp_live_state_t;

#if !RLP_HEADLESS
void rlp_live_init(void);

/* ---- UI task ---- */

/* True: the pixels were for the web page and must not go to the display. */
bool rlp_live_flush(const lv_area_t *area, const lv_color_t *px);
/* The pointer of the web page, for the input driver. Not called while the panel is touched. */
bool rlp_live_pointer(int16_t *x, int16_t *y);
void rlp_live_panel_touched(void);
bool rlp_live_is_down(void);
/* The last touch or key came from the web page. */
bool rlp_live_from_web(void);
void rlp_live_service(void);
#endif

/* ---- Web server task ---- */

/* Before the bands. all: the page has no picture yet. */
rlp_live_state_t rlp_live_open(bool all, uint16_t *w, uint16_t *h);
/* The next changed band: a header of 4 bytes (line, lines, length as uint16) and the packed pixels.
 * Returns the size, 0 when there is none or the state is no longer RLP_LIVE_ON. */
size_t rlp_live_next_band(uint8_t *buf, size_t cap);
size_t rlp_live_band_max(uint16_t w);
void   rlp_live_send_pointer(bool down, int x, int y);
void   rlp_live_send_key(int key);
