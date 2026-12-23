#pragma once
/* 2.4 and 2.8 inch boards with CST816/CST820 touch: 2432W328C, 2432S024C
 * Not tested on hardware. Pins: board files of github.com/bmorcelli/Launcher.
 */
#include "cyd_common.h"

#define RLP_HW_COMPAT_ID          "ESP32-2432W328C"
#define RLP_CATALOG               "CYD-2432W328C"
#define RLP_LCD_WIDTH             320
#define RLP_LCD_HEIGHT            240
#define RLP_PANEL_ST7789          0
#define RLP_TFT_BL_GPIO           27

#define RLP_TOUCH_CAP             RLP_TOUCH_CST8XX
#define RLP_TOUCH_PIN_SDA         33
#define RLP_TOUCH_PIN_SCL         32
#define RLP_TOUCH_PIN_RST         25
#define RLP_TOUCH_PIN_INT         21
