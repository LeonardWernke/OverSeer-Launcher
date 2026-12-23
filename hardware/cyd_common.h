#pragma once
/* Parts that the ESP32 boards of the "Cheap Yellow Display" family share */
#define RLP_LCD_SPI_HOST          SPI2_HOST
#define RLP_LCD_PIN_MISO          12
#define RLP_LCD_PIN_MOSI          13
#define RLP_LCD_PIN_SCLK          14
#define RLP_LCD_PIN_CS            15
#define RLP_LCD_PIN_DC            2
#define RLP_LCD_CLK_HZ            (40 * 1000 * 1000)

#define RLP_SD_SPI_HOST           SPI3_HOST
#define RLP_SD_PIN_SCK            18
#define RLP_SD_PIN_MISO           19
#define RLP_SD_PIN_MOSI           23
#define RLP_SD_PIN_CS             5

#define RLP_BOOT_BTN_GPIO         0
#define RLP_LED_R_GPIO            4    /* On at low level */
#define RLP_LED_G_GPIO            16
#define RLP_LED_B_GPIO            17
#define RLP_LDR_GPIO              34
#define RLP_SPEAKER_GPIO          26

#define RLP_HAS_BATTERY_ADC       0
#define RLP_HAS_PSRAM             0
#define RLP_FLASH_EXPECTED_BYTES  (4 * 1024 * 1024)

#define RLP_TOUCH_CLK_HZ          (2 * 1000 * 1000)
#define RLP_TOUCH_PIN_CS          33
#define RLP_TOUCH_PIN_IRQ         36
