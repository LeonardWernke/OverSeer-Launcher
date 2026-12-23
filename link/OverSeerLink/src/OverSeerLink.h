#pragma once
/*
 * OverSeer Link: shows the screen of an app in the browser and lets you tap it with the mouse.
 *
 * With PlatformIO and TFT_eSPI or Arduino_GFX nothing has to be called, see docs/APP_LINK.md. The page is at
 * http://<address of the board>:8088/ as soon as the app is in a Wi-Fi network.
 *
 * Build flags, all optional:
 *   OVERSEER_LINK_PORT       8088
 *   OVERSEER_LINK_PIN        "123456"; without it a new random PIN at each start, shown on the screen
 *   OVERSEER_LINK_SSID, OVERSEER_LINK_PASS   for apps that do not use Wi-Fi themselves. They end up in
 *                            the .bin file: do not give it to others.
 *   OVERSEER_LINK_RAW_X0, _X1, _Y0, _Y1      raw touch values at the edges, for apps that use
 *                            XPT2046_Touchscreen: the same numbers as in the map() calls of the app
 *   LINK_PIN_SCLK, _MOSI, _MISO, _CS, _DC    all five, for apps with Arduino_GFX on other display pins
 *                            than 14, 13, 12, 15, 2
 */
#include <stdint.h>

/* The next key typed on the page, 0: none. For apps that want a keyboard. */
char overseerLinkKey(void);
/* For apps that are not built with wrap.py: call it in loop(). */
void overseerLinkPoll(void);
/* The mouse of the page in screen positions. True: pressed. */
bool overseerLinkTouch(uint16_t *x, uint16_t *y);
