#pragma once
/*
 * Picks the board. It is chosen by CONFIG_RLP_BOARD_* (firmware/main/Kconfig.projbuild), which the
 * files in firmware/configs/boards set. Without a choice, also in the host tests: ESP32-2432S024R.
 *
 * To add a board: a header here, an entry in Kconfig.projbuild, a file in firmware/configs/boards
 * and an environment in platformio.ini. Only the ESP32-2432S024R has been tested on hardware.
 */
#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#endif

#if CONFIG_RLP_BOARD_S028R || CONFIG_RLP_BOARD_S028R_2USB
#include "board_cyd_2432s028r.h"
#elif CONFIG_RLP_BOARD_W328C
#include "board_cyd_2432w328c.h"
#elif CONFIG_RLP_BOARD_S032R || CONFIG_RLP_BOARD_S032C
#include "board_cyd_2432s032.h"
#elif CONFIG_RLP_BOARD_S035R || CONFIG_RLP_BOARD_S035C
#include "board_cyd_3248s035.h"
#elif CONFIG_RLP_BOARD_ES3C28P
#include "board_es3c28p.h"
#elif CONFIG_RLP_BOARD_TDECK
#include "board_tdeck.h"
#else
#include "board_cyd_2432s024r.h"
#define RLP_HAS_LOADER  1 /* Large apps: the loader knows only this board (loader/) */
#define RLP_HAS_APP_FIX 1 /* The display fixes for apps are made for this panel */
/* Words in the file names of the app catalog that mean this board */
#define RLP_CATALOG_WORDS "S024R", "S024_GUITION", "W328R"
#endif

/* ---- Defaults ---- */
#ifndef RLP_HAS_LOADER
#define RLP_HAS_LOADER  0
#endif
#ifndef RLP_HAS_APP_FIX
#define RLP_HAS_APP_FIX 0
#endif
#ifndef RLP_CATALOG
#define RLP_CATALOG "CYD" /* Category in the app catalog */
#endif
#ifndef RLP_CATALOG_WORDS
#define RLP_CATALOG_WORDS "" /* None: the category holds only this board */
#endif
#ifndef RLP_PANEL_ST7796
#define RLP_PANEL_ST7796 0
#endif
#ifndef RLP_LCD_INVERT
#define RLP_LCD_INVERT 0
#endif
#ifndef RLP_LCD_MADCTL /* Value of register 0x36 for rotation 0 to 3 */
#define RLP_LCD_MADCTL { 0x48, 0x28, 0x88, 0xE8 }
#endif
#define RLP_HAS_RGB (RLP_LED_R_GPIO >= 0) /* Coloured light on three pins, on at low level */
#define RLP_TOUCH_CST8XX 1
#define RLP_TOUCH_FT6X36 2
#define RLP_TOUCH_GT911  3
#ifndef RLP_TOUCH_CAP /* Kind of capacitive touch chip, 0: XPT2046 */
#define RLP_TOUCH_CAP 0
#endif
#ifndef RLP_TOUCH_SOFT_SPI /* 1: the touch chip has pins of its own and no free SPI controller */
#define RLP_TOUCH_SOFT_SPI 0
#endif
#ifndef RLP_PINS_HIGH /* Pins that must be high from the start: power switches, unused chips */
#define RLP_PINS_HIGH { -1 }
#endif
