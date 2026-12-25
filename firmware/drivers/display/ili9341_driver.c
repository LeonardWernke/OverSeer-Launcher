#include "display/ili9341_driver.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_manager/app_prefs.h"
#include "board.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"

#define LCD_MAX_TX_BYTES (RLP_LCD_MAX_WIDTH * 24 * 2 + 16)
#define LIGHTS (int)(sizeof(g_board.light) / sizeof(g_board.light[0]))

static spi_device_handle_t s_lcd = NULL;
static uint32_t s_panel_id = 0;
static uint8_t  s_brightness = 210;
static uint8_t  s_rotation = 1;
static bool     s_upright = false;
static bool     s_sleeping = false;
static int      s_write_hz = RLP_LCD_CLK_HZ; /* See lcd_boost() */
static uint32_t s_refresh_mhz = 0;           /* Measured, in 1/1000 Hz. 0 = unknown */

/* Bits in spi_transaction_t.user */
#define TX_DATA 1U /* Level of the data/command pin */
#define TX_DONE 2U /* Call s_done_cb when sent */

static SemaphoreHandle_t s_lock = NULL; /* The UI and the web server both use the display */
static spi_transaction_t s_async;       /* The one transfer that may run in the background */
static bool              s_async_busy = false;
static rlp_lcd_done_cb_t s_done_cb = NULL;
static void             *s_done_arg = NULL;

static void lcd_lock(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void lcd_unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }

static void IRAM_ATTR lcd_pre_tx_cb(spi_transaction_t *t) {
    gpio_set_level(RLP_LCD_PIN_DC, (int)((uintptr_t)t->user & TX_DATA));
}

static void IRAM_ATTR lcd_post_tx_cb(spi_transaction_t *t) {
    if (((uintptr_t)t->user & TX_DONE) && s_done_cb) s_done_cb(s_done_arg);
}

/* Polling transfers are only allowed when no background transfer is open. */
static void lcd_wait(void) {
    if (!s_async_busy) return;
    spi_transaction_t *done = NULL;
    spi_device_get_trans_result(s_lcd, &done, portMAX_DELAY);
    s_async_busy = false;
}

static void lcd_cmd(uint8_t cmd) {
    lcd_wait();
    spi_transaction_t t;
    memset(&t, 0, sizeof(t));
    t.length = 8;
    t.tx_buffer = &cmd;
    t.user = (void *)0;
    t.override_freq_hz = s_write_hz;
    spi_device_polling_transmit(s_lcd, &t);
}

static void lcd_data(const uint8_t *data, size_t len) {
    if (len == 0) return;
    spi_transaction_t t;
    memset(&t, 0, sizeof(t));
    t.length = len * 8;
    t.tx_buffer = data;
    t.user = (void *)TX_DATA;
    t.override_freq_hz = s_write_hz;
    spi_device_polling_transmit(s_lcd, &t);
}

static void lcd_cmd_data(uint8_t cmd, const uint8_t *data, size_t len) {
    lcd_cmd(cmd);
    lcd_data(data, len);
}

static uint32_t lcd_probe_id4(void) {
    uint8_t rx[4] = {0};
    lcd_cmd(0xD3);
    spi_transaction_t t;
    memset(&t, 0, sizeof(t));
    t.length = 32;
    t.rxlength = 32;
    t.rx_buffer = rx;
    t.user = (void *)TX_DATA;
    if (spi_device_polling_transmit(s_lcd, &t) != ESP_OK) return 0;
    return ((uint32_t)rx[1] << 16) | ((uint32_t)rx[2] << 8) | rx[3];
}

void rlp_lcd_set_rotation(uint8_t rot) {
    if (!s_lcd) return;
    lcd_lock();
    s_rotation = rot & 3U;
    s_upright = rlp_pref_get(RLP_PREF_UPRIGHT) != 0U;
    uint8_t m = g_board.madctl[(s_rotation - (s_upright ? 1U : 0U)) & 3U];
    if (rlp_pref_get(RLP_PREF_LCD_COLORS) & 2U) m ^= 0x08U; /* Red and blue changed over */
    lcd_cmd_data(0x36, &m, 1);
    lcd_unlock();
}

bool rlp_lcd_is_upright(void) { return s_upright; }
int  rlp_lcd_width(void)      { return s_upright ? RLP_LCD_HEIGHT : RLP_LCD_WIDTH; }
int  rlp_lcd_height(void)     { return s_upright ? RLP_LCD_WIDTH : RLP_LCD_HEIGHT; }

static void lcd_send_inversion(void) {
    lcd_cmd(g_board.invert != ((rlp_pref_get(RLP_PREF_LCD_COLORS) & 1U) != 0U) ? 0x21 : 0x20);
}

void rlp_lcd_apply_colors(void) {
    if (!s_lcd) return;
    lcd_lock();
    lcd_send_inversion();
    lcd_unlock();
    rlp_lcd_set_rotation(s_rotation);
}

/*
 * Panel voltages, refresh rate and gamma. Without them the ILI9341 runs on chip
 * defaults that do not match this glass, which shows as faint flicker.
 * Values: TFT_eSPI "ILI9341_2" setup, with the refresh rate raised to 100 Hz.
 * Format: command, length, data...
 */
static const uint8_t k_init_st7796[] = { /* TFT_eSPI */
    0xF0, 1, 0xC3, 0xF0, 1, 0x96, /* Open the extra commands */
    0xB4, 1, 0x01,
    0xB6, 3, 0x80, 0x02, 0x3B,
    0xE8, 8, 0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33,
    0xC1, 1, 0x06,
    0xC2, 1, 0xA7,
    0xC5, 1, 0x18,
    0xE0, 14, 0xF0, 0x09, 0x0B, 0x06, 0x04, 0x15, 0x2F, 0x54, 0x42, 0x3C, 0x17, 0x14, 0x18, 0x1B,
    0xE1, 14, 0xE0, 0x09, 0x0B, 0x06, 0x04, 0x03, 0x2B, 0x43, 0x42, 0x3B, 0x16, 0x14, 0x17, 0x1B,
    0xF0, 1, 0x3C, 0xF0, 1, 0x69,
};
static const uint8_t k_init_ili9341[] = {
    0xCF, 3, 0x00, 0xC1, 0x30,
    0xED, 4, 0x64, 0x03, 0x12, 0x81,
    0xE8, 3, 0x85, 0x00, 0x78,
    0xCB, 5, 0x39, 0x2C, 0x00, 0x34, 0x02,
    0xF7, 1, 0x20,
    0xEA, 2, 0x00, 0x00,
    0xC0, 1, 0x10,             /* Power control 1 */
    0xC1, 1, 0x00,             /* Power control 2 */
    0xC5, 2, 0x30, 0x30,       /* VCOM */
    0xC7, 1, 0xB7,             /* VCOM offset */
    0xB1, 2, 0x00, 0x13,       /* 100 Hz */
    0xB6, 3, 0x08, 0x82, 0x27, /* Display function */
    0xF2, 1, 0x00,             /* 3-gamma off */
    0x26, 1, 0x01,
    0xE0, 15, 0x0F, 0x2A, 0x28, 0x08, 0x0E, 0x08, 0x54, 0xA9, 0x43, 0x0A, 0x0F, 0x00, 0x00, 0x00, 0x00,
    0xE1, 15, 0x00, 0x15, 0x17, 0x07, 0x11, 0x06, 0x2B, 0x56, 0x3C, 0x05, 0x10, 0x0F, 0x3F, 0x3F, 0x0F,
};

static void lcd_send_panel_init(void) {
    if (g_board.panel == RLP_PANEL_ST7789) return; /* Good with its defaults */
    const bool st = g_board.panel == RLP_PANEL_ST7796;
    const uint8_t *init = st ? k_init_st7796 : k_init_ili9341;
    const size_t len = st ? sizeof(k_init_st7796) : sizeof(k_init_ili9341);
    for (size_t i = 0; i + 1U < len; i += 2U + init[i + 1U]) {
        uint8_t buf[15]; /* DMA cannot read from flash */
        memcpy(buf, &init[i + 2U], init[i + 1U]);
        lcd_cmd_data(init[i], buf, init[i + 1U]);
    }
}

static void lcd_set_window(int x1, int y1, int x2, int y2);

/* ---- Boost: the display finds its own limits ----
 * The bus: the ESP32 can send at 40 or 80 MHz. 80 is far beyond the data sheet, and panels differ: some
 * take it, others lose single pixels. So noise is written at 80 MHz and read back. One wrong pixel in
 * any round means 40 MHz. The result is kept, and rechecked at each start and while the board runs.
 * The refresh rate: set to the fastest value of the data sheet, then measured with the line counter of
 * the panel. After a crash everything runs at the standard speed. */
#if CONFIG_IDF_TARGET_ESP32
#define BOOST_HZ      (80 * 1000 * 1000)
#define READ_HZ       (8 * 1000 * 1000)
#define TEST_ROWS     8
#define TEST_ROUNDS   48   /* The first time */
#define START_ROUNDS  2    /* At each later start */
#define WATCH_EVERY   200U /* Transfers between two checks of the running display */

enum { BUS_UNTESTED = 0, BUS_FAST, BUS_STANDARD }; /* RLP_PREF_LCD_BUS */

static bool s_redraw = false;

/* The answer starts with one byte without meaning. The caller has acquired the bus. */
static bool lcd_read(uint8_t cmd, uint8_t *rx, size_t len) {
    lcd_wait();
    spi_transaction_t t;
    memset(&t, 0, sizeof(t));
    t.length = 8;
    t.tx_buffer = &cmd;
    t.flags = SPI_TRANS_CS_KEEP_ACTIVE;
    t.override_freq_hz = READ_HZ;
    if (spi_device_polling_transmit(s_lcd, &t) != ESP_OK) return false;
    memset(&t, 0, sizeof(t));
    t.length = len * 8U;
    t.rxlength = len * 8U;
    t.rx_buffer = rx;
    t.user = (void *)TX_DATA;
    t.override_freq_hz = READ_HZ;
    return spi_device_polling_transmit(s_lcd, &t) == ESP_OK;
}

/* Is this what the panel holds? px as sent (big-endian), rx has room for 1 + 3 * n bytes */
static bool lcd_holds(int x1, int y1, int x2, int y2, const uint16_t *px, uint8_t *rx) {
    const size_t n = (size_t)(x2 - x1 + 1) * (size_t)(y2 - y1 + 1);
    lcd_set_window(x1, y1, x2, y2);
    if (!lcd_read(0x2E, rx, 1U + 3U * n)) return false;
    const uint8_t *g = rx + 1;
    for (size_t i = 0; i < n; ++i, g += 3) {
        const uint16_t want = __builtin_bswap16(px[i]);
        const uint16_t got = (uint16_t)(((g[0] & 0xF8U) << 8) | ((g[1] & 0xFCU) << 3) | (g[2] >> 3));
        const uint16_t turned = (uint16_t)(((g[2] & 0xF8U) << 8) | ((g[1] & 0xFCU) << 3) | (g[0] >> 3));
        if (want != got && want != turned) return false;
    }
    return true;
}

static bool lcd_bus_ok(int hz, int rounds) {
    const int w = rlp_lcd_width();
    const size_t n = (size_t)w * TEST_ROWS;
    uint16_t *tx = (uint16_t *)heap_caps_malloc(n * 2U, MALLOC_CAP_DMA);
    uint8_t *rx = (uint8_t *)heap_caps_malloc(n * 3U + 4U, MALLOC_CAP_DMA);
    bool ok = tx && rx;
    const int before = s_write_hz;
    for (int r = 0; r < rounds && ok; ++r) {
        esp_fill_random(tx, n * 2U);
        /* The hardest case for the data line: all bits change with each pixel */
        if (r % 4 == 3) for (size_t i = 0; i < n; ++i) tx[i] = (i & 1U) ? 0xFFFFU : 0U;
        s_write_hz = hz;
        lcd_set_window(0, 0, w - 1, TEST_ROWS - 1);
        lcd_data((const uint8_t *)tx, n * 2U);
        s_write_hz = RLP_LCD_CLK_HZ;
        ok = lcd_holds(0, 0, w - 1, TEST_ROWS - 1, tx, rx);
    }
    s_write_hz = before;
    free(tx);
    free(rx);
    return ok;
}

/* Time between two starts of the line counter. 0 = no believable answer */
static uint32_t lcd_measure_refresh(void) {
    WORD_ALIGNED_ATTR uint8_t rx[4];
    int last = 0, starts = 0;
    int64_t first = 0;
    const int64_t begin = esp_timer_get_time();
    while (esp_timer_get_time() - begin < 60000) {
        if (!lcd_read(0x45, rx, sizeof(rx))) return 0;
        const int line = (((rx[1] << 8) | rx[2]) >> 7) & 0x1FF;
        if (line + 100 < last) {
            const int64_t now = esp_timer_get_time();
            if (starts++ == 0) first = now;
            else if (starts == 4) return (uint32_t)(3000000000LL / (now - first));
        }
        last = line;
    }
    return 0;
}

static void lcd_boost_refresh(void) {
    if (g_board.panel != RLP_PANEL_ILI9341) return;
    static const uint8_t kFast[2] = { 0x00, 0x10 }, kStandard[2] = { 0x00, 0x13 }; /* 119 and 100 Hz by the data sheet */
    uint8_t rate[2] = { kFast[0], kFast[1] };
    lcd_cmd_data(0xB1, rate, 2);
    s_refresh_mhz = lcd_measure_refresh();
    if (s_refresh_mhz >= 80000U && s_refresh_mhz <= 180000U) return;
    s_refresh_mhz = 0;
    memcpy(rate, kStandard, 2);
    lcd_cmd_data(0xB1, rate, 2);
}

static void lcd_boost(void) {
    const esp_reset_reason_t why = esp_reset_reason();
    if (rlp_pref_get(RLP_PREF_LCD_BOOST) == 0U || why == ESP_RST_PANIC || why == ESP_RST_INT_WDT ||
        why == ESP_RST_TASK_WDT || why == ESP_RST_WDT || why == ESP_RST_BROWNOUT) return;
    if (spi_device_acquire_bus(s_lcd, portMAX_DELAY) != ESP_OK) return;
    const uint32_t known = rlp_pref_get(RLP_PREF_LCD_BUS);
    if (known != BUS_STANDARD) {
        /* A panel that cannot be read back at the standard speed cannot be tested either */
        const bool fast = lcd_bus_ok(RLP_LCD_CLK_HZ, 1) &&
                          lcd_bus_ok(BOOST_HZ, known == BUS_FAST ? START_ROUNDS : TEST_ROUNDS);
        if (fast) s_write_hz = BOOST_HZ;
        const uint32_t now = fast ? BUS_FAST : BUS_STANDARD;
        if (now != known) rlp_pref_set(RLP_PREF_LCD_BUS, now);
    }
    lcd_boost_refresh();
    spi_device_release_bus(s_lcd);
}

/* The last row with something in it. Lost pixels move everything after them, but one plain colour looks
 * the same when moved. -1 = all rows are plain */
static int lcd_telling_row(int w, int rows, const uint16_t *px) {
    for (int y = rows - 1; y >= 0; --y) {
        const uint16_t *p = px + (size_t)y * (size_t)w;
        for (int x = 1; x < w; ++x) if (p[x] != p[0]) return y;
    }
    return -1;
}

static void lcd_watch(int x1, int x2, int y, const uint16_t *row) {
    uint8_t *rx = (uint8_t *)heap_caps_malloc((size_t)(x2 - x1 + 1) * 3U + 4U, MALLOC_CAP_DMA);
    if (!rx) return;
    if (spi_device_acquire_bus(s_lcd, portMAX_DELAY) == ESP_OK) {
        const bool ok = lcd_holds(x1, y, x2, y, row, rx);
        spi_device_release_bus(s_lcd);
        if (!ok) {
            s_write_hz = RLP_LCD_CLK_HZ;
            s_redraw = true;
            rlp_pref_set(RLP_PREF_LCD_BUS, BUS_STANDARD);
            rlp_log_event(RLP_LOG_WARN, "lcd", "Wrong pixels at 80 MHz: back to 40 MHz");
        }
    }
    free(rx);
}

bool rlp_lcd_take_redraw(void) {
    const bool r = s_redraw;
    s_redraw = false;
    return r;
}
#else
static void lcd_boost(void) {}
bool rlp_lcd_take_redraw(void) { return false; }
#endif

void rlp_lcd_boost_str(char *out, size_t len) {
    const unsigned mhz = (unsigned)(s_write_hz / 1000000);
    if (s_refresh_mhz) snprintf(out, len, "%u Hz, bus %u MHz", (unsigned)((s_refresh_mhz + 500U) / 1000U), mhz);
    else snprintf(out, len, "bus %u MHz", mhz);
}

static void lcd_start_panel(uint8_t rotation) {
    lcd_cmd(0x01);
    vTaskDelay(pdMS_TO_TICKS(120));
    s_panel_id = lcd_probe_id4();
    lcd_send_panel_init();
    lcd_cmd(0x11);
    vTaskDelay(pdMS_TO_TICKS(120));
    uint8_t pixfmt = 0x55;
    lcd_cmd_data(0x3A, &pixfmt, 1);
    lcd_send_inversion();
    rlp_lcd_set_rotation(rotation);
    lcd_cmd(0x29);
    vTaskDelay(pdMS_TO_TICKS(20));
}

void rlp_lcd_restart_panel(void) {
    if (!s_lcd) return;
    s_write_hz = RLP_LCD_CLK_HZ;
    lcd_start_panel(s_rotation);
}

esp_err_t rlp_lcd_init(uint8_t rotation, uint8_t brightness, bool boost) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    gpio_config_t dc_cfg = {
        .pin_bit_mask = (1ULL << RLP_LCD_PIN_DC),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&dc_cfg);

    spi_bus_config_t buscfg = {
        .mosi_io_num = RLP_LCD_PIN_MOSI,
        .miso_io_num = RLP_LCD_PIN_MISO,
        .sclk_io_num = RLP_LCD_PIN_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_MAX_TX_BYTES,
    };
    esp_err_t err = spi_bus_initialize(RLP_LCD_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        rlp_log_event(RLP_LOG_ERR, "lcd", "spi_bus_init fail: %s", esp_err_to_name(err));
        return err;
    }

    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = RLP_LCD_CLK_HZ,
        .mode = 0,
        .spics_io_num = RLP_LCD_PIN_CS,
        .queue_size = 4,
        .pre_cb = lcd_pre_tx_cb,
        .post_cb = lcd_post_tx_cb,
    };
    err = spi_bus_add_device(RLP_LCD_SPI_HOST, &devcfg, &s_lcd);
    if (err != ESP_OK) return err;

    lcd_start_panel(rotation);
    if (boost) lcd_boost(); /* While the light is off */

    ledc_timer_config_t tcfg = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 12000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config(&tcfg);
    for (int i = 0; i < LIGHTS; ++i) {
        if (g_board.light[i] < 0) continue;
        gpio_hold_dis(g_board.light[i]); /* See rlp_lcd_keep_light() */
        ledc_channel_config_t ccfg = {
            .gpio_num = g_board.light[i],
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = (ledc_channel_t)(LEDC_CHANNEL_0 + i),
            .timer_sel = LEDC_TIMER_0,
            .duty = 0,
            .hpoint = 0,
        };
        ledc_channel_config(&ccfg);
    }
    rlp_lcd_set_brightness(brightness);
    rlp_lcd_fill_screen(0x0000);
    char speed[32];
    rlp_lcd_boost_str(speed, sizeof(speed));
    rlp_log_event(RLP_LOG_INFO, "lcd", "OK (ID4=0x%06lX BL=GPIO%d, %s)",
                  (unsigned long)s_panel_id, g_board.light[0], speed);
    return ESP_OK;
}

static void lcd_light(uint8_t duty) {
    for (int i = 0; i < LIGHTS; ++i) {
        if (g_board.light[i] < 0) continue;
        ledc_set_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)(LEDC_CHANNEL_0 + i), duty);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)(LEDC_CHANNEL_0 + i));
    }
}

void rlp_lcd_set_brightness(uint8_t brightness) {
    s_brightness = brightness;
    if (!s_sleeping) lcd_light(brightness);
}

void rlp_lcd_keep_light(void) {
    for (int i = 0; i < LIGHTS; ++i) {
        if (g_board.light[i] < 0) continue;
        ledc_stop(LEDC_LOW_SPEED_MODE, (ledc_channel_t)(LEDC_CHANNEL_0 + i), 1);
        gpio_hold_en(g_board.light[i]);
    }
}

uint8_t rlp_lcd_get_brightness(void) { return s_brightness; }

void rlp_lcd_set_sleep(bool sleep_on) {
    if (s_sleeping == sleep_on || !s_lcd) return;
    lcd_lock();
    s_sleeping = sleep_on;
    if (sleep_on) {
        lcd_light(0);
        lcd_cmd(0x28);
        lcd_cmd(0x10);
    } else {
        lcd_cmd(0x11);
        vTaskDelay(pdMS_TO_TICKS(100));
        lcd_cmd(0x29);
        lcd_light(s_brightness);
    }
    lcd_unlock();
}

bool rlp_lcd_is_sleeping(void) { return s_sleeping; }
uint32_t rlp_lcd_get_panel_id(void) { return s_panel_id; }

static void lcd_set_window(int x1, int y1, int x2, int y2) {
    uint8_t col[4] = { (uint8_t)(x1 >> 8), (uint8_t)(x1 & 0xFF),
                       (uint8_t)(x2 >> 8), (uint8_t)(x2 & 0xFF) };
    uint8_t row[4] = { (uint8_t)(y1 >> 8), (uint8_t)(y1 & 0xFF),
                       (uint8_t)(y2 >> 8), (uint8_t)(y2 & 0xFF) };
    lcd_cmd_data(0x2A, col, 4);
    lcd_cmd_data(0x2B, row, 4);
    lcd_cmd(0x2C);
}

void rlp_lcd_flush_async(int x1, int y1, int x2, int y2, const uint16_t *pixels,
                         rlp_lcd_done_cb_t done, void *arg) {
    size_t bytes = (x2 < x1 || y2 < y1) ? 0U : (size_t)(x2 - x1 + 1) * (size_t)(y2 - y1 + 1) * 2U;
    if (!s_lcd || !pixels || bytes == 0U || bytes > LCD_MAX_TX_BYTES) {
        rlp_lcd_flush_rect(x1, y1, x2, y2, pixels);
        done(arg);
        return;
    }
#if CONFIG_IDF_TARGET_ESP32
    static uint32_t count = 0;
    const int w = x2 - x1 + 1;
    const int y = s_write_hz != RLP_LCD_CLK_HZ && ++count >= WATCH_EVERY ? lcd_telling_row(w, y2 - y1 + 1, pixels) : -1;
    if (y >= 0) {
        count = 0;
        lcd_lock();
        lcd_set_window(x1, y1, x2, y2);
        lcd_data((const uint8_t *)pixels, bytes);
        lcd_watch(x1, x2, y1 + y, pixels + (size_t)w * (size_t)y);
        lcd_unlock();
        done(arg);
        return;
    }
#endif
    lcd_lock();
    lcd_set_window(x1, y1, x2, y2);
    memset(&s_async, 0, sizeof(s_async));
    s_async.length = bytes * 8U;
    s_async.tx_buffer = pixels;
    s_async.user = (void *)(TX_DATA | TX_DONE);
    s_async.override_freq_hz = s_write_hz;
    s_done_cb = done;
    s_done_arg = arg;
    bool queued = spi_device_queue_trans(s_lcd, &s_async, portMAX_DELAY) == ESP_OK;
    if (queued) s_async_busy = true;
    lcd_unlock();
    if (!queued) done(arg);
}

void rlp_lcd_flush_rect(int x1, int y1, int x2, int y2, const uint16_t *pixels) {
    if (!s_lcd || !pixels || x2 < x1 || y2 < y1) return;
    lcd_lock();
    lcd_set_window(x1, y1, x2, y2);

    size_t total_bytes = (size_t)(x2 - x1 + 1) * (size_t)(y2 - y1 + 1) * 2;
    const uint8_t *src = (const uint8_t *)pixels;
    while (total_bytes > 0) {
        size_t chunk = total_bytes > (LCD_MAX_TX_BYTES - 16) ? (LCD_MAX_TX_BYTES - 16) : total_bytes;
        lcd_data(src, chunk);
        src += chunk;
        total_bytes -= chunk;
    }
    lcd_unlock();
}

void rlp_lcd_fill_rect(int x, int y, int w, int h, uint16_t rgb565_be) {
    if (w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > rlp_lcd_width()) w = rlp_lcd_width() - x;
    if (y + h > rlp_lcd_height()) h = rlp_lcd_height() - y;
    if (w <= 0 || h <= 0) return;

    /* Used only by the test pattern, so do not reserve this memory permanently. */
    size_t max_px = (size_t)RLP_LCD_WIDTH * 8;
    uint16_t *buf = (uint16_t *)heap_caps_malloc(max_px * sizeof(uint16_t), MALLOC_CAP_DMA);
    if (!buf) return;
    for (size_t i = 0; i < max_px; ++i) buf[i] = rgb565_be;

    int rows_per_chunk = (int)(max_px / (size_t)w);
    if (rows_per_chunk < 1) rows_per_chunk = 1;
    for (int ry = 0; ry < h; ry += rows_per_chunk) {
        int rh = (ry + rows_per_chunk <= h) ? rows_per_chunk : (h - ry);
        rlp_lcd_flush_rect(x, y + ry, x + w - 1, y + ry + rh - 1, buf);
    }
    free(buf);
}

void rlp_lcd_fill_screen(uint16_t rgb565_be) {
    rlp_lcd_fill_rect(0, 0, rlp_lcd_width(), rlp_lcd_height(), rgb565_be);
}

void rlp_lcd_draw_crosshair(int cx, int cy, uint16_t rgb565_be) {
    rlp_lcd_fill_rect(cx - 12, cy - 1, 25, 3, rgb565_be);
    rlp_lcd_fill_rect(cx - 1, cy - 12, 3, 25, rgb565_be);
    rlp_lcd_fill_rect(cx - 3, cy - 3, 7, 7, 0xFFFF);
}

void rlp_lcd_draw_test_pattern(void) {
    /* Big-endian RGB565 bars: Red, Green, Blue, Cyan, Yellow, White */
    const uint16_t bars[6] = { 0x00F8, 0xE007, 0x1F00, 0xFF07, 0xE0FF, 0xFFFF };
    const int sw = rlp_lcd_width();
    int bw = sw / 6;
    for (int i = 0; i < 6; ++i) {
        int x = i * bw;
        int w = (i == 5) ? (sw - x) : bw;
        rlp_lcd_fill_rect(x, 0, w, rlp_lcd_height(), bars[i]);
    }
}
