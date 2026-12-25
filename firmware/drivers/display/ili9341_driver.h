#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/** boost false: no test of the fastest speed, for a panel that is not known yet */
esp_err_t rlp_lcd_init(uint8_t rotation, uint8_t brightness, bool boost);
/** After g_board has got another panel */
void      rlp_lcd_restart_panel(void);
void      rlp_lcd_set_brightness(uint8_t brightness);
uint8_t   rlp_lcd_get_brightness(void);
/** rotation is 1 or 3 (landscape). RLP_PREF_UPRIGHT turns the picture by 90 degrees from there. */
void      rlp_lcd_set_rotation(uint8_t rotation);
bool      rlp_lcd_is_upright(void);
int       rlp_lcd_width(void);
int       rlp_lcd_height(void);
/** Call after RLP_PREF_LCD_COLORS has changed. Panels of one board type differ. */
void      rlp_lcd_apply_colors(void);
void      rlp_lcd_set_sleep(bool sleep_on);
bool      rlp_lcd_is_sleeping(void);
/** Full light that stays on over the restart into an app. Apps for the 2.8 inch board switch
 *  another pin, so the screen would stay dark. The next rlp_lcd_init() or RESET ends it. */
void      rlp_lcd_keep_light(void);
uint32_t  rlp_lcd_get_panel_id(void);
/** What RLP_PREF_LCD_BOOST has reached, such as "136 Hz, bus 40 MHz" */
void      rlp_lcd_boost_str(char *out, size_t len);
/** True once after wrong pixels were found: draw everything again. */
bool      rlp_lcd_take_redraw(void);
void      rlp_lcd_flush_rect(int x1, int y1, int x2, int y2, const uint16_t *pixels);

/** Called when a background transfer is done. May run in an interrupt. */
typedef void (*rlp_lcd_done_cb_t)(void *arg);

/** Like rlp_lcd_flush_rect(), but returns at once. pixels must stay unchanged until done runs. */
void      rlp_lcd_flush_async(int x1, int y1, int x2, int y2, const uint16_t *pixels,
                              rlp_lcd_done_cb_t done, void *arg);

void      rlp_lcd_fill_rect(int x, int y, int w, int h, uint16_t rgb565_be);
void      rlp_lcd_fill_screen(uint16_t rgb565_be);
void      rlp_lcd_draw_crosshair(int cx, int cy, uint16_t rgb565_be);
void      rlp_lcd_draw_test_pattern(void);
