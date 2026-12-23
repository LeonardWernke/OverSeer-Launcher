#pragma once

/**
 * @file board_cyd_2432s024r.h
 * @brief Verified pin & hardware limits for Sunton ESP32-2432S024R (CYD 2.4" Resistive).
 *
 * Physical unit verified on COM5 (2026-12-20):
 *   - SoC:   ESP32-D0WD-V3 (revision v3.1), 240 MHz dual-core, 520 KB SRAM, no PSRAM
 *   - Flash: 4 MB (32 Mbit, Manufacturer 0x20, Device 0x4016, 3.3 V)
 *   - USB:   CH340 UART bridge (VID:PID 1A86:7523)
 *
 * IMPORTANT: Sunton clones vary between 2.4" (2432S024R) and 2.8" (2432S028R).
 * Override RLP_TFT_BL_GPIO, RLP_TOUCH_SHARED_HSPI, or RLP_PANEL_ST7789 via
 * build flags if your PCB revision differs.
 */

#ifndef RLP_HW_COMPAT_ID
#define RLP_HW_COMPAT_ID          "ESP32-2432S024R"
#endif

#ifndef RLP_TFT_BL_GPIO
#define RLP_TFT_BL_GPIO           27   /* 2.4" S024R = 27 (2.8" S028R = 21) */
#endif

#ifndef RLP_TOUCH_SHARED_HSPI
#define RLP_TOUCH_SHARED_HSPI     1    /* 1 = shared 12/13/14, 0 = split 25/32/39 */
#endif

#ifndef RLP_PANEL_ST7789
#define RLP_PANEL_ST7789          0    /* 0 = ILI9341 (default), 1 = ST7789 */
#endif

/* Display Geometry */
#define RLP_LCD_NATIVE_W          240
#define RLP_LCD_NATIVE_H          320
#define RLP_LCD_WIDTH             320  /* Landscape rotation 1 */
#define RLP_LCD_HEIGHT            240

/* Display SPI Bus (HSPI / SPI2_HOST) */
#define RLP_LCD_SPI_HOST          SPI2_HOST
#define RLP_LCD_PIN_MISO          12   /* Strapping pin: MUST stay LOW at boot! */
#define RLP_LCD_PIN_MOSI          13
#define RLP_LCD_PIN_SCLK          14
#define RLP_LCD_PIN_CS            15
#define RLP_LCD_PIN_DC            2
#define RLP_LCD_PIN_RST           (-1) /* Tied to EN / reset rail on PCB */
#define RLP_LCD_CLK_HZ            (40 * 1000 * 1000) /* 80 MHz breaks the picture on this panel */

/* Touch Controller (XPT2046 Resistive) */
#if RLP_TOUCH_SHARED_HSPI
#define RLP_TOUCH_SPI_HOST        SPI2_HOST
#define RLP_TOUCH_PIN_SCLK        RLP_LCD_PIN_SCLK
#define RLP_TOUCH_PIN_MOSI        RLP_LCD_PIN_MOSI
#define RLP_TOUCH_PIN_MISO        RLP_LCD_PIN_MISO
#else
#define RLP_TOUCH_SPI_HOST        SPI3_HOST
#define RLP_TOUCH_PIN_SCLK        25
#define RLP_TOUCH_PIN_MOSI        32
#define RLP_TOUCH_PIN_MISO        39
#endif
#define RLP_TOUCH_PIN_CS          33
#define RLP_TOUCH_PIN_IRQ         36   /* Input-only */
#define RLP_TOUCH_CLK_HZ          (2 * 1000 * 1000)

/* Optional MicroSD Card (VSPI / SPI3_HOST) */
#define RLP_SD_SPI_HOST           SPI3_HOST
#define RLP_SD_PIN_SCK            18
#define RLP_SD_PIN_MISO           19
#define RLP_SD_PIN_MOSI           23
#define RLP_SD_PIN_CS             5

/* Onboard Peripherals */
#define RLP_BOOT_BTN_GPIO         0    /* Active LOW strapping pin */
#define RLP_LED_R_GPIO            4    /* Common anode: LOW = ON */
#define RLP_LED_G_GPIO            16   /* Common anode: LOW = ON */
#define RLP_LED_B_GPIO            17   /* Common anode: LOW = ON */
#define RLP_LDR_GPIO              34   /* Input-only ADC1_CH6 */
#define RLP_SPEAKER_GPIO          26   /* DAC2 -> SC8002B amp (P4) */

/* Exposed Expansion Connectors (CN1 / P3 — verify PCB silkscreen!) */
#define RLP_EXP_I2C_SDA_GPIO      21
#define RLP_EXP_I2C_SCL_GPIO      22
#define RLP_EXP_AUX_IN_GPIO       35   /* Input-only, no internal pull-up */

/* Hardware Capability Flags */
#define RLP_HAS_BATTERY_ADC       0    /* No onboard fuel gauge or divider */
#define RLP_HAS_PSRAM             0
#define RLP_HAS_NATIVE_USB        0
#define RLP_FLASH_EXPECTED_BYTES  (4 * 1024 * 1024)
