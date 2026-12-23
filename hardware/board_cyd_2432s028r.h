#pragma once
/* 2.8 inch, resistive touch on pins of its own. The version with two USB sockets has another panel
 * that shows inverted colours.
 * Not tested on hardware. Pins: board files of github.com/bmorcelli/Launcher.
 */
#include "cyd_common.h"

#if CONFIG_RLP_BOARD_S028R_2USB
#define RLP_HW_COMPAT_ID          "ESP32-2432S028R-2USB"
#define RLP_LCD_INVERT            1
#define RLP_CATALOG_WORDS         "2USB", "2-USB"
#else
#define RLP_HW_COMPAT_ID          "ESP32-2432S028R"
#define RLP_CATALOG_WORDS         "S028", "1USB"
#endif
#define RLP_LCD_WIDTH             320
#define RLP_LCD_HEIGHT            240
#define RLP_PANEL_ST7789          0
#define RLP_TFT_BL_GPIO           21

#define RLP_TOUCH_SOFT_SPI        1
#define RLP_TOUCH_PIN_SCLK        25
#define RLP_TOUCH_PIN_MOSI        32
#define RLP_TOUCH_PIN_MISO        39
