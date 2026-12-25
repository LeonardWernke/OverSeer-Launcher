#include "touchscreen/xpt2046_driver.h"
#include "touchscreen/cap_touch.h"

#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "configuration_manager/configuration_manager.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "display/ili9341_driver.h"
#include "logging_manager/logging_manager.h"
#include "lvgl.h"

static spi_device_handle_t s_touch = NULL;
static uint16_t s_xmin = 300, s_xmax = 3900, s_ymin = 300, s_ymax = 3900;
static bool s_inv_x = false, s_inv_y = false, s_swap_xy = false;

static bool is_xpt(void) { return g_board.touch == RLP_TOUCH_XPT_SHARED || g_board.touch == RLP_TOUCH_XPT_OWN; }

static int cmp_u16(const void *a, const void *b) {
    uint16_t va = *(const uint16_t *)a;
    uint16_t vb = *(const uint16_t *)b;
    return (va > vb) - (va < vb);
}

static int cmp_i32(const void *a, const void *b) {
    int32_t va = *(const int32_t *)a;
    int32_t vb = *(const int32_t *)b;
    return (va > vb) - (va < vb);
}

/* Pins of its own and no free SPI controller */
static bool soft_transfer(const uint8_t *tx, uint8_t *rx, size_t len) {
    gpio_set_level(RLP_TOUCH_PIN_CS, 0);
    for (size_t i = 0; i < len; ++i) {
        uint8_t in = 0;
        for (int bit = 7; bit >= 0; --bit) {
            gpio_set_level(RLP_TOUCH_PIN_MOSI, (tx[i] >> bit) & 1);
            gpio_set_level(RLP_TOUCH_PIN_SCLK, 1);
            in = (uint8_t)((in << 1) | gpio_get_level(RLP_TOUCH_PIN_MISO));
            gpio_set_level(RLP_TOUCH_PIN_SCLK, 0);
        }
        rx[i] = in;
    }
    gpio_set_level(RLP_TOUCH_PIN_CS, 1);
    return true;
}

static bool touch_transfer(const uint8_t *tx, uint8_t *rx, size_t len) {
    if (g_board.touch == RLP_TOUCH_XPT_OWN) return soft_transfer(tx, rx, len);
    if (!s_touch) return false;
    spi_transaction_t t;
    memset(&t, 0, sizeof(t));
    t.length = len * 8;
    t.rxlength = len * 8;
    t.tx_buffer = tx;
    t.rx_buffer = rx;
    return spi_device_polling_transmit(s_touch, &t) == ESP_OK;
}

/* Matches LovyanGFX Touch_XPT2046 57-byte burst: keeps ADC/Vref on (PD0=1)
 * and finishes with 0x80 to re-enable PENIRQ cleanly. Does NOT hard-block on
 * GPIO36 IRQ so clone PCBs with weak/floating T_IRQ still register touches. */
static bool xpt_raw(rlp_touch_diag_t *out) {
    /* Static, word-aligned and a multiple of 4 bytes: otherwise the SPI driver allocates a DMA
     * copy on every poll, which fragments the heap and fails when memory is low.
     * Only the main task polls touch. The three extra bytes after 0x80 are ignored. */
    static DMA_ATTR uint8_t tx[60];
    static DMA_ATTR uint8_t rx[60];
    memset(tx, 0, sizeof(tx));
    memset(rx, 0, sizeof(rx));
    tx[0] = 0x91;  /* Y  */
    tx[2] = 0xB1;  /* Z1 */
    tx[4] = 0xD1;  /* X  */
    tx[6] = 0xC1;  /* Z2 */
    memcpy(&tx[8],  tx, 8);
    memcpy(&tx[16], tx, 16);
    memcpy(&tx[32], tx, 24);
    tx[56] = 0x80; /* Power down + enable PENIRQ */

    if (!touch_transfer(tx, rx, sizeof(tx))) return false;

    uint16_t xt[7], yt[7], z1t[7], z2t[7];
    int32_t  zt[7];
    size_t ix = 0, iy = 0, iz = 0, iz1 = 0, iz2 = 0;

    for (size_t j = 0; j < 7; ++j) {
        const uint8_t *d = &rx[j * 8];
        int y  = ((d[1] << 8) | d[2]) >> 3;
        int z1 = ((d[3] << 8) | d[4]) >> 3;
        int x  = ((d[5] << 8) | d[6]) >> 3;
        int z2 = ((d[7] << 8) | d[8]) >> 3;
        int z  = 0x3200 + y - x + (((d[3] << 8 | d[4]) - (d[7] << 8 | d[8])) >> 1);

        if (x > 128 && x <= 3968) xt[ix++] = (uint16_t)x;
        if (y > 128 && y <= 3968) yt[iy++] = (uint16_t)y;
        z1t[iz1++] = (uint16_t)z1;
        z2t[iz2++] = (uint16_t)z2;
        if (z > 0) zt[iz++] = z;
    }

    int irq = gpio_get_level(RLP_TOUCH_PIN_IRQ);
    if (out) {
        out->irq_level = irq;
        qsort(z1t, iz1, sizeof(uint16_t), cmp_u16);
        qsort(z2t, iz2, sizeof(uint16_t), cmp_u16);
        out->z1 = z1t[iz1 / 2];
        out->z2 = z2t[iz2 / 2];
    }

    /* Require valid in-range X/Y samples and meaningful Z1/pressure (prevents floating noise) */
    if (ix < 3 || iy < 3 || iz < 3) return false;

    qsort(xt, ix, sizeof(uint16_t), cmp_u16);
    qsort(yt, iy, sizeof(uint16_t), cmp_u16);
    qsort(zt, iz, sizeof(int32_t),  cmp_i32);

    uint16_t mx = xt[ix / 2];
    uint16_t my = yt[iy / 2];
    int32_t  mz = zt[iz / 2];
    uint16_t mz1 = z1t[iz1 / 2];

    if (out) {
        out->raw_x = mx;
        out->raw_y = my;
        out->pressure = mz >> 8;
    }
    /* When not polling IRQ, reject idle noise using Z1 or strong pressure + IRQ hint */
    if (mz1 < 40 && irq != 0) return false;
    return (mz >> 8) > 0;
}

static esp_err_t xpt_init(void) {
    gpio_config_t irq_cfg = {
        .pin_bit_mask = (1ULL << RLP_TOUCH_PIN_IRQ),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&irq_cfg);

    if (g_board.touch == RLP_TOUCH_XPT_OWN) {
        gpio_config_t out_cfg = {
            .pin_bit_mask = (1ULL << RLP_TOUCH_PIN_CS) | (1ULL << RLP_TOUCH_PIN_SCLK) | (1ULL << RLP_TOUCH_PIN_MOSI),
            .mode = GPIO_MODE_OUTPUT,
        };
        gpio_config(&out_cfg);
        gpio_set_level(RLP_TOUCH_PIN_CS, 1);
        gpio_set_level(RLP_TOUCH_PIN_SCLK, 0);
        gpio_config_t in_cfg = { .pin_bit_mask = 1ULL << RLP_TOUCH_PIN_MISO, .mode = GPIO_MODE_INPUT };
        gpio_config(&in_cfg);
    } else {
        spi_device_interface_config_t devcfg = {
            .clock_speed_hz = RLP_TOUCH_CLK_HZ,
            .mode = 0,
            .spics_io_num = RLP_TOUCH_PIN_CS,
            .queue_size = 2,
        };
        esp_err_t err = spi_bus_add_device(RLP_LCD_SPI_HOST, &devcfg, &s_touch);
        if (err != ESP_OK) return err;
    }

    rlp_touch_diag_t d = {0};
    xpt_raw(&d);
    rlp_log_event(RLP_LOG_INFO, "touch", "XPT2046 burst OK (CS=%d IRQ=%d(lvl=%d) Z1=%u Z2=%u)",
                  RLP_TOUCH_PIN_CS, RLP_TOUCH_PIN_IRQ, d.irq_level, d.z1, d.z2);
    return ESP_OK;
}

/* Finger positions times 8 have about the range of the resistive chip, so the calibration works the
 * same way. It also finds out how the touch glass is turned, which differs between boards. */
static bool touch_raw(rlp_touch_diag_t *out) {
    if (is_xpt()) return xpt_raw(out);
    uint16_t x = 0, y = 0;
    if (!rlp_cap_read(&x, &y)) return false;
    if (out) {
        out->raw_x = (uint16_t)(x * 8U);
        out->raw_y = (uint16_t)(y * 8U);
        out->pressure = 1;
    }
    return true;
}

esp_err_t rlp_touch_init(void) {
    if (g_board.touch == RLP_TOUCH_NONE) return ESP_ERR_NOT_FOUND;
    return is_xpt() ? xpt_init() : rlp_cap_init();
}

void rlp_touch_set_transform(const uint16_t cal[4], bool inv_x, bool inv_y, bool swap_xy) {
    if (cal && cal[1] > cal[0] + 200 && cal[3] > cal[2] + 200) {
        s_xmin = cal[0]; s_xmax = cal[1]; s_ymin = cal[2]; s_ymax = cal[3];
    }
    s_inv_x = inv_x;
    s_inv_y = inv_y;
    s_swap_xy = swap_xy;
}

static bool s_down = false;

bool rlp_touch_is_down(void) { return s_down; }

bool rlp_touch_read(int16_t *out_x, int16_t *out_y) {
    rlp_touch_diag_t d = {0};
    s_down = touch_raw(&d);
    if (!s_down) return false;

    uint16_t ax = s_swap_xy ? d.raw_y : d.raw_x;
    uint16_t ay = s_swap_xy ? d.raw_x : d.raw_y;

    int32_t x = ((int32_t)ax - s_xmin) * RLP_LCD_WIDTH  / (int32_t)(s_xmax - s_xmin);
    int32_t y = ((int32_t)ay - s_ymin) * RLP_LCD_HEIGHT / (int32_t)(s_ymax - s_ymin);
    if (s_inv_x) x = (RLP_LCD_WIDTH  - 1) - x;
    if (s_inv_y) y = (RLP_LCD_HEIGHT - 1) - y;

    if (x < 0) x = 0;
    if (x >= RLP_LCD_WIDTH)  x = RLP_LCD_WIDTH - 1;
    if (y < 0) y = 0;
    if (y >= RLP_LCD_HEIGHT) y = RLP_LCD_HEIGHT - 1;

    /* The calibration is always for the landscape picture. Upright is that turned by 90 degrees. */
    const bool up = rlp_lcd_is_upright();
    if (out_x) *out_x = (int16_t)(up ? (RLP_LCD_HEIGHT - 1) - y : x);
    if (out_y) *out_y = (int16_t)(up ? x : y);
    return true;
}

/* cx and cy are landscape positions, see rlp_touch_read(). */
static void draw_cal_screen(int step, int cx, int cy, bool captured, const char *hint) {
    if (rlp_lcd_is_upright()) {
        const int lx = cx;
        cx = (RLP_LCD_HEIGHT - 1) - cy;
        cy = lx;
    }
    const rlp_config_t *cfg = rlp_cfg_get();
    uint32_t c_bg = cfg ? cfg->theme_bg     : RLP_DEFAULT_THEME_BG;
    uint32_t c_ac = cfg ? cfg->theme_accent : RLP_DEFAULT_THEME_ACCENT;
    uint32_t c_tx = cfg ? cfg->theme_text   : RLP_DEFAULT_THEME_TEXT;

    lv_obj_t *scr = lv_scr_act();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(c_bg), 0);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* Center instructions */
    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "TOUCH CALIBRATION");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(c_ac), 0);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -26);

    lv_obj_t *sub = lv_label_create(scr);
    lv_label_set_text_fmt(sub, "%s", hint);
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(c_tx), 0);
    lv_obj_align(sub, LV_ALIGN_CENTER, 0, -2);

    /* Progress dots */
    for (int i = 0; i < 4; ++i) {
        lv_obj_t *dot = lv_obj_create(scr);
        lv_obj_set_size(dot, 12, 12);
        lv_obj_set_style_radius(dot, 0, 0);
        lv_obj_set_style_border_width(dot, 1, 0);
        lv_obj_set_style_pad_all(dot, 0, 0);
        lv_color_t c = (i < step) ? lv_color_hex(0x4ADE80)
                     : (i == step) ? lv_color_hex(captured ? 0x4ADE80 : c_ac)
                     : lv_color_hex(0x1E293B);
        lv_obj_set_style_bg_color(dot, c, 0);
        lv_obj_set_style_border_color(dot, (i == step) ? lv_color_hex(0xFFFFFF) : c, 0);
        lv_obj_align(dot, LV_ALIGN_CENTER, (i - 1) * 22 - 11, 24);
    }

    lv_obj_t *skip = lv_label_create(scr);
    lv_label_set_text(skip, "Press BOOT button to skip");
    lv_obj_set_style_text_font(skip, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(skip, lv_color_hex(0x64748B), 0);
    lv_obj_align(skip, LV_ALIGN_CENTER, 0, 50);

    /* Corner target box + crosshair */
    uint32_t tc = captured ? 0x4ADE80 : c_ac;
    lv_obj_t *ring = lv_obj_create(scr);
    lv_obj_set_size(ring, 30, 30);
    lv_obj_set_pos(ring, cx - 15, cy - 15);
    lv_obj_set_style_radius(ring, 0, 0);
    lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(ring, 2, 0);
    lv_obj_set_style_border_color(ring, lv_color_hex(tc), 0);

    lv_obj_t *h = lv_obj_create(scr);
    lv_obj_set_size(h, 38, 2);
    lv_obj_set_pos(h, cx - 19, cy - 1);
    lv_obj_set_style_bg_color(h, lv_color_hex(tc), 0);
    lv_obj_set_style_border_width(h, 0, 0);

    lv_obj_t *v = lv_obj_create(scr);
    lv_obj_set_size(v, 2, 38);
    lv_obj_set_pos(v, cx - 1, cy - 19);
    lv_obj_set_style_bg_color(v, lv_color_hex(tc), 0);
    lv_obj_set_style_border_width(v, 0, 0);

    lv_obj_t *center = lv_obj_create(scr);
    lv_obj_set_size(center, 6, 6);
    lv_obj_set_pos(center, cx - 3, cy - 3);
    lv_obj_set_style_radius(center, 0, 0);
    lv_obj_set_style_bg_color(center, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(center, 0, 0);

    lv_refr_now(NULL);
}

static bool capture_point(int step, int cx, int cy, uint16_t *out_rx, uint16_t *out_ry) {
    char hint[48];
    snprintf(hint, sizeof(hint), "Tap the center of target %d of 4", step + 1);
    draw_cal_screen(step, cx, cy, false, hint);

    uint32_t sum_x = 0, sum_y = 0, samples = 0;
    int64_t last_dbg = esp_timer_get_time();

    while (true) {
        if (gpio_get_level(RLP_BOOT_BTN_GPIO) == 0) {
            rlp_log_event(RLP_LOG_WARN, "touch", "Calibration skipped via BOOT button");
            return false;
        }

        rlp_touch_diag_t d = {0};
        if (touch_raw(&d)) {
            sum_x += d.raw_x;
            sum_y += d.raw_y;
            samples++;
            if (samples >= 3) {
                *out_rx = (uint16_t)(sum_x / samples);
                *out_ry = (uint16_t)(sum_y / samples);
                draw_cal_screen(step, cx, cy, true, "Captured! Lift finger...");
                /* Wait for clean release (BOOT escapes if sensor stuck) */
                while (touch_raw(&d) && gpio_get_level(RLP_BOOT_BTN_GPIO) != 0) {
                    vTaskDelay(pdMS_TO_TICKS(25));
                }
                vTaskDelay(pdMS_TO_TICKS(160));
                return true;
            }
        } else {
            sum_x = 0; sum_y = 0; samples = 0;
            if (esp_timer_get_time() - last_dbg > 3000000LL) {
                last_dbg = esp_timer_get_time();
                rlp_log_event(RLP_LOG_INFO, "touch",
                              "Waiting pt%d: IRQ=%d Z1=%u Z2=%u raw=(%u,%u)",
                              step + 1, d.irq_level, d.z1, d.z2, d.raw_x, d.raw_y);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

bool rlp_touch_run_calibration(uint16_t out_cal[4], bool *out_swap_xy,
                               bool *out_inv_x, bool *out_inv_y) {
    const int pts[4][2] = {
        { 26, 26 },
        { RLP_LCD_WIDTH - 27, 26 },
        { 26, RLP_LCD_HEIGHT - 27 },
        { RLP_LCD_WIDTH - 27, RLP_LCD_HEIGHT - 27 },
    };

    /* Wait for BOOT release first so the hold that started calibration cannot skip it. */
    if (gpio_get_level(RLP_BOOT_BTN_GPIO) == 0) {
        draw_cal_screen(0, pts[0][0], pts[0][1], false, "Release BOOT button to start");
        while (gpio_get_level(RLP_BOOT_BTN_GPIO) == 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        vTaskDelay(pdMS_TO_TICKS(80));
    }

    rlp_log_event(RLP_LOG_INFO, "touch", "Touch calibration started (4 corners)");

    for (int attempt = 0; attempt < 3; ++attempt) {
        uint16_t rx[4] = {0}, ry[4] = {0};
        for (int i = 0; i < 4; ++i) {
            if (!capture_point(i, pts[i][0], pts[i][1], &rx[i], &ry[i])) {
                return false;
            }
            rlp_log_event(RLP_LOG_INFO, "touch", "Cal pt%d (%d,%d) -> raw(%u,%u)",
                          i + 1, pts[i][0], pts[i][1], rx[i], ry[i]);
        }

        int dx_r = abs((int)rx[1] - (int)rx[0]);
        int dy_r = abs((int)ry[1] - (int)ry[0]);
        bool swap = (dy_r > dx_r);

        int32_t sx[4], sy[4];
        for (int i = 0; i < 4; ++i) {
            sx[i] = swap ? ry[i] : rx[i];
            sy[i] = swap ? rx[i] : ry[i];
        }

        int32_t left   = (sx[0] + sx[2]) / 2;
        int32_t right  = (sx[1] + sx[3]) / 2;
        int32_t top    = (sy[0] + sy[1]) / 2;
        int32_t bottom = (sy[2] + sy[3]) / 2;

        bool inv_x = (right < left);
        bool inv_y = (bottom < top);
        if (inv_x) { int32_t t = left; left = right; right = t; }
        if (inv_y) { int32_t t = top;  top = bottom; bottom = t; }

        int32_t span_x = right - left;
        int32_t span_y = bottom - top;
        if (span_x < 400 || span_y < 400) {
            rlp_log_event(RLP_LOG_WARN, "touch", "Cal attempt %d rejected: span too small (%ld, %ld)",
                          attempt + 1, (long)span_x, (long)span_y);
            if (attempt < 2) {
                draw_cal_screen(0, pts[0][0], pts[0][1], false, "Span too small - retry");
                vTaskDelay(pdMS_TO_TICKS(900));
            }
            continue;
        }

        int32_t diff_l = abs((int)(sx[0] - sx[2]));
        int32_t diff_r = abs((int)(sx[1] - sx[3]));
        int32_t diff_t = abs((int)(sy[0] - sy[1]));
        int32_t diff_b = abs((int)(sy[2] - sy[3]));
        if (diff_l * 5 >= span_x || diff_r * 5 >= span_x ||
            diff_t * 5 >= span_y || diff_b * 5 >= span_y) {
            rlp_log_event(RLP_LOG_WARN, "touch",
                          "Cal attempt %d rejected: inconsistent corners L=%ld R=%ld T=%ld B=%ld (span %ld,%ld)",
                          attempt + 1, (long)diff_l, (long)diff_r, (long)diff_t, (long)diff_b,
                          (long)span_x, (long)span_y);
            if (attempt < 2) {
                draw_cal_screen(0, pts[0][0], pts[0][1], false, "Inconsistent taps - retry");
                vTaskDelay(pdMS_TO_TICKS(900));
            }
            continue;
        }

        int32_t pad_x = (span_x * 26) / (RLP_LCD_WIDTH  - 53);
        int32_t pad_y = (span_y * 26) / (RLP_LCD_HEIGHT - 53);
        int32_t xmin  = left - pad_x;  if (xmin < 0) xmin = 0;
        int32_t xmax  = right + pad_x; if (xmax > 4095) xmax = 4095;
        int32_t ymin  = top - pad_y;   if (ymin < 0) ymin = 0;
        int32_t ymax  = bottom + pad_y; if (ymax > 4095) ymax = 4095;

        out_cal[0] = (uint16_t)xmin;
        out_cal[1] = (uint16_t)xmax;
        out_cal[2] = (uint16_t)ymin;
        out_cal[3] = (uint16_t)ymax;
        if (out_swap_xy) *out_swap_xy = swap;
        if (out_inv_x)   *out_inv_x   = inv_x;
        if (out_inv_y)   *out_inv_y   = inv_y;

        rlp_touch_set_transform(out_cal, inv_x, inv_y, swap);
        rlp_log_event(RLP_LOG_INFO, "touch", "Cal OK [%u,%u,%u,%u] swap=%d inv=%d,%d",
                      out_cal[0], out_cal[1], out_cal[2], out_cal[3], swap, inv_x, inv_y);
        return true;
    }

    rlp_log_event(RLP_LOG_WARN, "touch", "Calibration failed after 3 attempts");
    return false;
}

bool rlp_touch_calibrate_and_save(void) {
    rlp_config_t *cfg = rlp_cfg_get();
    if (!cfg || g_board.touch == RLP_TOUCH_NONE) return false;
    uint16_t cal[4] = {0};
    bool swap = false, ix = false, iy = false;
    if (!rlp_touch_run_calibration(cal, &swap, &ix, &iy)) {
        return false;
    }
    memcpy(cfg->touch_cal, cal, sizeof(cal));
    cfg->touch_cal_valid = 1;
    cfg->touch_swap_xy = swap ? 1 : 0;
    cfg->touch_invert_x = ix ? 1 : 0;
    cfg->touch_invert_y = iy ? 1 : 0;
    esp_err_t err = rlp_cfg_save();
    if (err != ESP_OK) {
        rlp_log_event(RLP_LOG_ERR, "touch", "Calibration not saved: %s", esp_err_to_name(err));
        return false;
    }
    rlp_log_event(RLP_LOG_INFO, "touch", "Touch calibration saved");
    return true;
}
