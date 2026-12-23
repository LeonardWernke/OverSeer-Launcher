#pragma once
/* 3.2 inch, ST7789. S032R: resistive touch, S032C: GT911
 * Not tested on hardware. Pins: board files of github.com/bmorcelli/Launcher.
 */
#include "cyd_common.h"

#define RLP_LCD_WIDTH             320
#define RLP_LCD_HEIGHT            240
#define RLP_PANEL_ST7789          1
#define RLP_LCD_MADCTL            { 0x00, 0x60, 0xC0, 0xA0 }
#define RLP_TFT_BL_GPIO           27

#if CONFIG_RLP_BOARD_S032C
#define RLP_HW_COMPAT_ID          "ESP32-2432S032C"
#define RLP_CATALOG               "CYD-2432S032C"
#define RLP_TOUCH_CAP             RLP_TOUCH_GT911
#define RLP_TOUCH_PIN_SDA         33
#define RLP_TOUCH_PIN_SCL         32
#define RLP_TOUCH_PIN_RST         25
#define RLP_TOUCH_PIN_INT         21
#else
#define RLP_HW_COMPAT_ID          "ESP32-2432S032R"
#define RLP_CATALOG               "CYD-2432S032R"
#define RLP_TOUCH_SPI_HOST        SPI2_HOST /* Same wires as the display */
#define RLP_TOUCH_PIN_SCLK        RLP_LCD_PIN_SCLK
#define RLP_TOUCH_PIN_MOSI        RLP_LCD_PIN_MOSI
#define RLP_TOUCH_PIN_MISO        RLP_LCD_PIN_MISO
#endif
