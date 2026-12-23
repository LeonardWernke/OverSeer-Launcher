#pragma once
/* 2.8 inch ESP32-S3 board with FT6336 touch (LCDWIKI ES3C28P)
 * Not tested on hardware. Pins: board files of github.com/bmorcelli/Launcher.
 */
#define RLP_HW_COMPAT_ID          "ES3C28P"
#define RLP_CATALOG               "es3c28p"
#define RLP_LCD_WIDTH             320
#define RLP_LCD_HEIGHT            240
#define RLP_PANEL_ST7789          0
#define RLP_LCD_INVERT            1
#define RLP_LCD_SPI_HOST          SPI2_HOST
#define RLP_LCD_PIN_MISO          13
#define RLP_LCD_PIN_MOSI          11
#define RLP_LCD_PIN_SCLK          12
#define RLP_LCD_PIN_CS            10
#define RLP_LCD_PIN_DC            46
#define RLP_LCD_CLK_HZ            (40 * 1000 * 1000)
#define RLP_TFT_BL_GPIO           45

#define RLP_TOUCH_CAP             RLP_TOUCH_FT6X36
#define RLP_TOUCH_PIN_SDA         16
#define RLP_TOUCH_PIN_SCL         15
#define RLP_TOUCH_PIN_RST         18
#define RLP_TOUCH_PIN_INT         17

/* The card slot has four data wires. SPI needs only these. */
#define RLP_SD_SPI_HOST           SPI3_HOST
#define RLP_SD_PIN_SCK            38
#define RLP_SD_PIN_MOSI           40
#define RLP_SD_PIN_MISO           39
#define RLP_SD_PIN_CS             47

#define RLP_PINS_HIGH             { 1 } /* Loudspeaker off */
#define RLP_BOOT_BTN_GPIO         0
#define RLP_LED_R_GPIO            (-1)
#define RLP_LED_G_GPIO            (-1)
#define RLP_LED_B_GPIO            (-1)
#define RLP_LDR_GPIO              (-1)
#define RLP_SPEAKER_GPIO          (-1)

#define RLP_HAS_BATTERY_ADC       0
#define RLP_HAS_PSRAM             1    /* Not used by the launcher */
#define RLP_FLASH_EXPECTED_BYTES  (16 * 1024 * 1024)
