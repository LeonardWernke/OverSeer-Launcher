#include "display/ili9341_driver.h"

#include <stdlib.h>
#include <string.h>
#include "app_manager/app_prefs.h"
#include "board.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"

#define LCD_MAX_TX_BYTES (RLP_LCD_WIDTH * 24 * 2 + 16)

static spi_device_handle_t s_lcd = NULL;
static uint32_t s_panel_id = 0;
static uint8_t  s_brightness = 210;
static uint8_t  s_rotation = 1;
static bool     s_upright = false;
static bool     s_sleeping = false;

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
    spi_device_polling_transmit(s_lcd, &t);
}

static void lcd_data(const uint8_t *data, size_t len) {
    if (len == 0) return;
    spi_transaction_t t;
    memset(&t, 0, sizeof(t));
    t.length = len * 8;
    t.tx_buffer = data;
    t.user = (void *)TX_DATA;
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
    static const uint8_t kMadctl[4] = RLP_LCD_MADCTL;
    s_rotation = rot & 3U;
    s_upright = rlp_pref_get(RLP_PREF_UPRIGHT) != 0U;
    uint8_t m = kMadctl[(s_rotation - (s_upright ? 1U : 0U)) & 3U];
    if (rlp_pref_get(RLP_PREF_LCD_COLORS) & 2U) m ^= 0x08U; /* Red and blue changed over */
    lcd_cmd_data(0x36, &m, 1);
    lcd_unlock();
}

bool rlp_lcd_is_upright(void) { return s_upright; }
int  rlp_lcd_width(void)      { return s_upright ? RLP_LCD_HEIGHT : RLP_LCD_WIDTH; }
int  rlp_lcd_height(void)     { return s_upright ? RLP_LCD_WIDTH : RLP_LCD_HEIGHT; }

static void lcd_send_inversion(void) {
    lcd_cmd((RLP_LCD_INVERT != 0) != ((rlp_pref_get(RLP_PREF_LCD_COLORS) & 1U) != 0U) ? 0x21 : 0x20);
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
#if RLP_PANEL_ST7796
static const uint8_t k_panel_init[] = { /* TFT_eSPI, ST7796 */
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
#elif !RLP_PANEL_ST7789
static const uint8_t k_panel_init[] = {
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
#endif

#if !RLP_PANEL_ST7789
static void lcd_send_panel_init(void) {
    for (size_t i = 0; i + 1U < sizeof(k_panel_init); i += 2U + k_panel_init[i + 1U]) {
        uint8_t buf[15]; /* DMA cannot read from flash */
        memcpy(buf, &k_panel_init[i + 2U], k_panel_init[i + 1U]);
        lcd_cmd_data(k_panel_init[i], buf, k_panel_init[i + 1U]);
    }
}
#endif

esp_err_t rlp_lcd_init(uint8_t rotation, uint8_t brightness) {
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

    lcd_cmd(0x01);
    vTaskDelay(pdMS_TO_TICKS(120));
    s_panel_id = lcd_probe_id4();
#if !RLP_PANEL_ST7789
    lcd_send_panel_init();
#endif

    lcd_cmd(0x11);
    vTaskDelay(pdMS_TO_TICKS(120));
    uint8_t pixfmt = 0x55;
    lcd_cmd_data(0x3A, &pixfmt, 1);
    lcd_send_inversion();
    rlp_lcd_set_rotation(rotation);
    lcd_cmd(0x29);
    vTaskDelay(pdMS_TO_TICKS(20));

    ledc_timer_config_t tcfg = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 12000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    gpio_hold_dis(RLP_TFT_BL_GPIO); /* See rlp_lcd_keep_light() */
    ledc_timer_config(&tcfg);
    ledc_channel_config_t ccfg = {
        .gpio_num = RLP_TFT_BL_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    ledc_channel_config(&ccfg);
    rlp_lcd_set_brightness(brightness);
    rlp_lcd_fill_screen(0x0000);
    rlp_log_event(RLP_LOG_INFO, "lcd", "OK (ID4=0x%06lX BL=GPIO%d)",
                  (unsigned long)s_panel_id, RLP_TFT_BL_GPIO);
    return ESP_OK;
}

void rlp_lcd_set_brightness(uint8_t brightness) {
    s_brightness = brightness;
    if (!s_sleeping) {
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, brightness);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    }
}

void rlp_lcd_keep_light(void) {
    ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 1);
    gpio_hold_en(RLP_TFT_BL_GPIO);
}

uint8_t rlp_lcd_get_brightness(void) { return s_brightness; }

void rlp_lcd_set_sleep(bool sleep_on) {
    if (s_sleeping == sleep_on || !s_lcd) return;
    lcd_lock();
    s_sleeping = sleep_on;
    if (sleep_on) {
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
        lcd_cmd(0x28);
        lcd_cmd(0x10);
    } else {
        lcd_cmd(0x11);
        vTaskDelay(pdMS_TO_TICKS(100));
        lcd_cmd(0x29);
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, s_brightness);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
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
    lcd_lock();
    lcd_set_window(x1, y1, x2, y2);
    memset(&s_async, 0, sizeof(s_async));
    s_async.length = bytes * 8U;
    s_async.tx_buffer = pixels;
    s_async.user = (void *)(TX_DATA | TX_DONE);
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
