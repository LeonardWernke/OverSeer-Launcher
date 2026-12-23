#pragma once
/* LilyGO T-Deck and T-Deck Plus (ESP32-S3). The keyboard, trackball and radio are not used.
 * Not tested on hardware. Pins: board files of github.com/bmorcelli/Launcher.
 */
#define RLP_HW_COMPAT_ID          "T-DECK"
#define RLP_CATALOG               "t-deck"
#define RLP_LCD_WIDTH             320
#define RLP_LCD_HEIGHT            240
#define RLP_PANEL_ST7789          1
#define RLP_LCD_MADCTL            { 0x00, 0x60, 0xC0, 0xA0 }
#define RLP_LCD_INVERT            1
#define RLP_LCD_SPI_HOST          SPI2_HOST
#define RLP_LCD_PIN_MISO          38
#define RLP_LCD_PIN_MOSI          41
#define RLP_LCD_PIN_SCLK          40
#define RLP_LCD_PIN_CS            12
#define RLP_LCD_PIN_DC            11
#define RLP_LCD_CLK_HZ            (40 * 1000 * 1000)
#define RLP_TFT_BL_GPIO           42

#define RLP_TOUCH_CAP             RLP_TOUCH_GT911
#define RLP_TOUCH_PIN_SDA         18
#define RLP_TOUCH_PIN_SCL         8
#define RLP_TOUCH_PIN_RST         (-1)
#define RLP_TOUCH_PIN_INT         16

/* Same wires as the display */
#define RLP_SD_SPI_HOST           SPI2_HOST
#define RLP_SD_PIN_SCK            40
#define RLP_SD_PIN_MISO           38
#define RLP_SD_PIN_MOSI           41
#define RLP_SD_PIN_CS             39

/* Power for the parts on the board, then the select pins of radio, display and card */
#define RLP_PINS_HIGH             { 10, 9, 12, 39 }
#define RLP_BOOT_BTN_GPIO         0
#define RLP_LED_R_GPIO            (-1)
#define RLP_LED_G_GPIO            (-1)
#define RLP_LED_B_GPIO            (-1)
#define RLP_LDR_GPIO              (-1)
#define RLP_SPEAKER_GPIO          (-1)

#define RLP_HAS_BATTERY_ADC       0
#define RLP_HAS_PSRAM             1    /* Not used by the launcher */
#define RLP_FLASH_EXPECTED_BYTES  (16 * 1024 * 1024)
