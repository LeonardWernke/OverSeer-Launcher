#pragma once
/*
 * One firmware for all boards with the same chip. The launcher finds out at the start which board it
 * runs on (core/hardware_manager/board_find.c) and fills in g_board. The macros below read from it.
 * What is the same on all boards of a chip is a constant.
 *
 * To add a board: a line in boards.c and, if its touch chip and panel do not tell it apart from the
 * others, a rule in rlp_board_pick(). Only the ESP32-2432S024R has been tested on hardware.
 * loader/ and monitor/ are for that board alone and use board_cyd_2432s024r.h.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#endif

/* These numbers are stored in the settings: do not change them, only add. */
typedef enum { RLP_PANEL_UNKNOWN = 0, RLP_PANEL_ILI9341, RLP_PANEL_ST7789, RLP_PANEL_ST7796 } rlp_panel_t;
typedef enum {
    RLP_TOUCH_NONE = 0,
    RLP_TOUCH_XPT_SHARED, /* XPT2046 on the wires of the display */
    RLP_TOUCH_XPT_OWN,    /* XPT2046 on pins of its own */
    RLP_TOUCH_CST8XX,
    RLP_TOUCH_FT6X36,
    RLP_TOUCH_GT911,
    RLP_TOUCH_COUNT
} rlp_touch_t;

typedef struct {
    const char *id;
    const char *catalog;  /* Category in the app catalog */
    const char *words[3]; /* In the file names of the catalog: this board. None: the category holds only this board */
    uint16_t    w, h;     /* Landscape */
    uint8_t     panel;    /* rlp_panel_t */
    uint8_t     touch;    /* rlp_touch_t */
    bool        invert;
    bool        tuned;    /* The loader for large apps and the display fixes for apps know this board */
    bool        keys;     /* Keyboard and trackball of the T-Deck */
    bool        sd_on_lcd; /* The card uses the wires of the display */
    uint8_t     madctl[4]; /* Register 0x36 for rotation 0 to 3 */
    int8_t      light[2];  /* Backlight. Two pins when it is not certain which one it is */
    int8_t      sda, scl, rst, irq; /* Capacitive touch */
    int8_t      miso, mosi, sclk, cs, dc; /* Display */
    int8_t      sd_sck, sd_miso, sd_mosi, sd_cs;
    int8_t      high[4];   /* High from the start: power switches, unused chips */
} rlp_board_t;

extern rlp_board_t       g_board;
extern const rlp_board_t k_boards[];
extern const size_t      k_board_count;

/* Pure rules, tested on the PC (tests/test_boards.c) */
/* What a panel answers to 0xD3 and 0x04, five bytes each, including bits without meaning */
rlp_panel_t rlp_board_panel_of(const uint8_t d3[5], const uint8_t id[5]);
/* Is an XPT2046 there? low and high: answers to a measurement while the line is pulled down and up */
bool        rlp_board_xpt_answers(const uint16_t *low, const uint16_t *high, size_t n);
/* The same for a line that cannot be pulled: the two temperature measurements must fit each other */
bool        rlp_board_xpt_plausible(const uint16_t *t0, const uint16_t *t1, size_t n);
/* Fills in g_board. ESP32: from the parts found. Unknown panel: taken for an ILI9341 */
void        rlp_board_pick(rlp_panel_t panel, rlp_touch_t touch);
void        rlp_board_use(size_t index, rlp_touch_t touch);
/* For the settings: which board was found last. 0 = none */
uint32_t    rlp_board_pack(void);
bool        rlp_board_unpack(uint32_t v, size_t *index, rlp_touch_t *touch);

#if CONFIG_RLP_HEADLESS
#define RLP_HEADLESS              1    /* No screen, no touch chip: firmware/headless */
#else
#define RLP_HEADLESS              0
#endif

#if CONFIG_IDF_TARGET_ESP32S3
#define RLP_IS_S3                 1
/* Updates are offered only to boards with this name: one file for all boards of the chip. */
#define RLP_HW_COMPAT_ID          (RLP_HEADLESS ? "ESP32-S3-HEADLESS" : "ESP32-S3")
/* Update files of a release are called NAME.json, NAME.fw and NAME.fwsig. ESP32 with a screen: manifest.json, .bin and .sig */
#define RLP_UPDATE_NAME           (RLP_HEADLESS ? "esp32-s3-headless" : "esp32-s3")
#define RLP_FLASH_EXPECTED_BYTES  (16 * 1024 * 1024)
#define RLP_HAS_PSRAM             1    /* Not used by the launcher */
#define RLP_HAS_LOADER            0
#define RLP_HAS_APP_FIX           0
#define RLP_LED_R_GPIO            (-1)
#define RLP_LED_G_GPIO            (-1)
#define RLP_LED_B_GPIO            (-1)
#define RLP_LDR_GPIO              (-1)
#define RLP_SPEAKER_GPIO          (-1)
#elif RLP_HEADLESS
/* Any board with an ESP32. What is on its pins is not known, so none is touched but BOOT. */
#define RLP_IS_S3                 0
#define RLP_HW_COMPAT_ID          "ESP32-HEADLESS"
#define RLP_UPDATE_NAME           "esp32-headless"
#define RLP_FLASH_EXPECTED_BYTES  (4 * 1024 * 1024)
#define RLP_HAS_PSRAM             0
#define RLP_HAS_LOADER            0
#define RLP_HAS_APP_FIX           0
#define RLP_LED_R_GPIO            (-1)
#define RLP_LED_G_GPIO            (-1)
#define RLP_LED_B_GPIO            (-1)
#define RLP_LDR_GPIO              (-1)
#define RLP_SPEAKER_GPIO          (-1)
#else
#define RLP_IS_S3                 0
/* The name of the first board, so that launchers from before the common firmware accept it. */
#define RLP_HW_COMPAT_ID          "ESP32-2432S024R"
#define RLP_UPDATE_NAME           ""
#define RLP_FLASH_EXPECTED_BYTES  (4 * 1024 * 1024)
#define RLP_HAS_PSRAM             0
#define RLP_HAS_LOADER            1    /* Built in. Whether this board can use it: RLP_BOARD_TUNED */
#define RLP_HAS_APP_FIX           1
#define RLP_LED_R_GPIO            4    /* On at low level */
#define RLP_LED_G_GPIO            16
#define RLP_LED_B_GPIO            17
#define RLP_LDR_GPIO              34
#define RLP_SPEAKER_GPIO          26
#endif
#define RLP_HAS_RGB               (RLP_LED_R_GPIO >= 0) /* Coloured light on three pins */
#define RLP_HAS_BATTERY_ADC       0
#define RLP_BOOT_BTN_GPIO         0
#define RLP_BOARD_TUNED           (g_board.tuned)

#define RLP_LCD_MAX_WIDTH         480
#define RLP_LCD_WIDTH             ((int)g_board.w)
#define RLP_LCD_HEIGHT            ((int)g_board.h)
#define RLP_LCD_SPI_HOST          SPI2_HOST
#define RLP_LCD_CLK_HZ            (40 * 1000 * 1000)
#define RLP_LCD_PIN_MISO          (g_board.miso)
#define RLP_LCD_PIN_MOSI          (g_board.mosi)
#define RLP_LCD_PIN_SCLK          (g_board.sclk)
#define RLP_LCD_PIN_CS            (g_board.cs)
#define RLP_LCD_PIN_DC            (g_board.dc)

#define RLP_SD_SPI_HOST           (g_board.sd_on_lcd ? SPI2_HOST : SPI3_HOST)
#define RLP_SD_PIN_SCK            (g_board.sd_sck)
#define RLP_SD_PIN_MISO           (g_board.sd_miso)
#define RLP_SD_PIN_MOSI           (g_board.sd_mosi)
#define RLP_SD_PIN_CS             (g_board.sd_cs)

/* XPT2046, only on ESP32 boards */
#define RLP_TOUCH_CLK_HZ          (2 * 1000 * 1000)
#define RLP_TOUCH_PIN_CS          33
#define RLP_TOUCH_PIN_IRQ         36
#define RLP_TOUCH_PIN_SCLK        25   /* RLP_TOUCH_XPT_OWN */
#define RLP_TOUCH_PIN_MOSI        32
#define RLP_TOUCH_PIN_MISO        39
