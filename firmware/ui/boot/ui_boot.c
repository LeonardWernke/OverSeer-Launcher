#include "boot/ui_boot.h"

#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "boot/eye_render.h"
#include "configuration_manager/configuration_manager.h"
#include "display/ili9341_driver.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hardware_manager/hardware_manager.h"
#include "logging_manager/logging_manager.h"
#include "lvgl.h"
#include "rlp_brand.h"
#include "touchscreen/xpt2046_driver.h"
#include "ui_text.h"

#define BOOT_EYE_Y_CENTER  68
#define BOOT_CELL          8   /* Character size */
#define BOOT_EYE_ROW0      1   /* Text rows used by the eye before it zooms */
#define BOOT_EYE_ROW1      16
#define BOOT_BAR_CELLS     28

static lv_obj_t *s_bar = NULL;
static lv_obj_t *s_lbl_status = NULL;
static char      s_boot_scratch[96];

static uint32_t mix_rgb(uint32_t a, uint32_t b, uint8_t pct_b) {
    uint32_t ar = (a >> 16) & 0xFFU, ag = (a >> 8) & 0xFFU, ab = a & 0xFFU;
    uint32_t br = (b >> 16) & 0xFFU, bg = (b >> 8) & 0xFFU, bb = b & 0xFFU;
    uint32_t r = (ar * (100U - pct_b) + br * pct_b) / 100U;
    uint32_t g = (ag * (100U - pct_b) + bg * pct_b) / 100U;
    uint32_t bl = (ab * (100U - pct_b) + bb * pct_b) / 100U;
    return (r << 16) | (g << 8) | bl;
}

typedef struct {
    uint16_t bg;
    uint16_t tone[RLP_EYE_TONE_COUNT];
} eye_colors_t;

static uint16_t rgb565_be(uint32_t rgb) {
    uint16_t c = (uint16_t)(((rgb >> 8) & 0xF800U) | ((rgb >> 5) & 0x07E0U) | ((rgb >> 3) & 0x001FU));
    return (uint16_t)((c >> 8) | (c << 8));
}

static eye_colors_t theme_eye_colors(void) {
    const rlp_config_t *cfg = rlp_cfg_get();
    uint32_t bg = cfg ? (cfg->theme_bg & 0xFFFFFFU) : RLP_DEFAULT_THEME_BG;
    uint32_t ac = cfg ? (cfg->theme_accent & 0xFFFFFFU) : RLP_DEFAULT_THEME_ACCENT;
    uint32_t tx = cfg ? (cfg->theme_text & 0xFFFFFFU) : RLP_DEFAULT_THEME_TEXT;
    eye_colors_t col;
    col.bg = rgb565_be(bg);
    col.tone[RLP_EYE_TONE_LID]       = rgb565_be(mix_rgb(bg, ac, 75));
    col.tone[RLP_EYE_TONE_WHITE]     = rgb565_be(mix_rgb(bg, tx, 45));
    col.tone[RLP_EYE_TONE_IRIS_DARK] = rgb565_be(mix_rgb(bg, ac, 60));
    col.tone[RLP_EYE_TONE_IRIS]      = rgb565_be(ac);
    col.tone[RLP_EYE_TONE_GLINT]     = rgb565_be(tx);
    return col;
}

/* Draw one 8x8 character from the 1-bit UNSCII font. px points at its top left pixel. */
static void draw_char(uint16_t *px, int stride, char ch, uint16_t color) {
    lv_font_glyph_dsc_t g;
    if (!lv_font_get_glyph_dsc(&lv_font_unscii_8, &g, (uint32_t)ch, 0)) return;
    const uint8_t *bits = lv_font_get_glyph_bitmap(&lv_font_unscii_8, (uint32_t)ch);
    if (!bits) return;
    int top = BOOT_CELL - g.ofs_y - g.box_h;
    unsigned bit = 0;
    for (int y = 0; y < g.box_h; ++y) {
        for (int x = 0; x < g.box_w; ++x, ++bit) {
            int dy = top + y, dx = g.ofs_x + x;
            if (dy < 0 || dy >= BOOT_CELL || dx < 0 || dx >= BOOT_CELL) continue;
            if (bits[bit >> 3] & (0x80U >> (bit & 7U))) px[dy * stride + dx] = color;
        }
    }
}

typedef struct {
    uint16_t *px;   /* Pixels of one text row */
    uint16_t *prev; /* Last drawn character and tone of each cell */
    int       cols;
    int       rows;
} eye_canvas_t;

static bool canvas_open(eye_canvas_t *cv, int width, int height) {
    cv->cols = width / BOOT_CELL;
    cv->rows = height / BOOT_CELL;
    size_t px_len = (size_t)width * BOOT_CELL * sizeof(uint16_t);
    size_t cells = (size_t)cv->cols * (size_t)cv->rows * sizeof(uint16_t);
    cv->px = (uint16_t *)malloc(px_len + cells);
    if (!cv->px) return false;
    cv->prev = cv->px + (size_t)width * BOOT_CELL;
    memset(cv->prev, 0xFF, cells); /* Draw everything the first time */
    return true;
}

/* Draw text rows [row0, row1) of the eye straight to the LCD. Sends only the changed part of a row. */
static void draw_eye_rows(eye_canvas_t *cv, int row0, int row1, int center_y,
                          const rlp_eye_pose_t *pose, const eye_colors_t *col) {
    for (int r = row0; r < row1; ++r) {
        uint16_t *prev = cv->prev + r * cv->cols;
        int first = cv->cols, last = -1;
        for (int c = 0; c < cv->cols; ++c) {
            rlp_eye_tone_t tone;
            char ch = rlp_eye_char(c * BOOT_CELL + BOOT_CELL / 2 - cv->cols * BOOT_CELL / 2,
                                   r * BOOT_CELL + BOOT_CELL / 2 - center_y, pose, &tone);
            uint16_t cell = (uint16_t)(ch == ' ' ? ' ' : ((unsigned)tone << 8) | (uint8_t)ch);
            if (cell == prev[c]) continue;
            prev[c] = cell;
            if (c < first) first = c;
            last = c;
        }
        if (last < 0) continue;
        int w = (last - first + 1) * BOOT_CELL;
        for (int i = 0; i < w * BOOT_CELL; ++i) cv->px[i] = col->bg;
        for (int c = first; c <= last; ++c) {
            char ch = (char)(prev[c] & 0xFFU);
            if (ch != ' ') draw_char(cv->px + (c - first) * BOOT_CELL, w, ch, col->tone[prev[c] >> 8]);
        }
        rlp_lcd_flush_rect(first * BOOT_CELL, r * BOOT_CELL,
                           first * BOOT_CELL + w - 1, (r + 1) * BOOT_CELL - 1, cv->px);
    }
}

static void set_bar(uint8_t percent) {
    char bar[BOOT_BAR_CELLS + 3];
    rlp_ui_ascii_bar(bar, sizeof(bar), percent);
    lv_label_set_text(s_bar, bar);
}

void rlp_ui_boot_show(const char *version, const char *hw_id) {
    const rlp_config_t *cfg = rlp_cfg_get();
    uint32_t c_bg  = cfg ? (cfg->theme_bg & 0xFFFFFFU) : RLP_DEFAULT_THEME_BG;
    uint32_t c_ac  = cfg ? (cfg->theme_accent & 0xFFFFFFU) : RLP_DEFAULT_THEME_ACCENT;
    uint32_t c_tx  = cfg ? (cfg->theme_text & 0xFFFFFFU) : RLP_DEFAULT_THEME_TEXT;
    uint32_t c_mut = mix_rgb(c_bg, c_tx, 55);

    lv_coord_t sw = lv_disp_get_hor_res(NULL);
    lv_coord_t sh = lv_disp_get_ver_res(NULL);
    if (sw <= 0) sw = RLP_LCD_WIDTH;
    if (sh <= 0) sh = RLP_LCD_HEIGHT;

    lv_obj_t *scr = lv_scr_act();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(c_bg), 0);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, RLP_BRAND_UPPER);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(c_ac), 0);
    lv_obj_set_style_text_letter_space(title, 4, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 134);

    lv_obj_t *sub = lv_label_create(scr);
    char ver_clean[32];
    char hw_clean[32];
    rlp_ui_text_sanitize(ver_clean, sizeof(ver_clean), version ? version : "?");
    rlp_ui_text_sanitize(hw_clean, sizeof(hw_clean), hw_id ? hw_id : "ESP32");
    lv_label_set_text_fmt(sub, "v%s  |  %s", ver_clean, hw_clean);
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(c_mut), 0);
    lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 160);

    s_bar = lv_label_create(scr);
    lv_obj_set_style_text_font(s_bar, &lv_font_unscii_8, 0);
    lv_obj_set_style_text_color(s_bar, lv_color_hex(c_ac), 0);
    set_bar(5);
    lv_obj_align(s_bar, LV_ALIGN_TOP_MID, 0, 182);

    s_lbl_status = lv_label_create(scr);
    lv_obj_set_width(s_lbl_status, sw - 28);
    lv_label_set_long_mode(s_lbl_status, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_lbl_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_lbl_status, "Starting core services...");
    lv_obj_set_style_text_font(s_lbl_status, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_lbl_status, lv_color_hex(c_mut), 0);
    lv_obj_align(s_lbl_status, LV_ALIGN_TOP_MID, 0, 200);

    lv_refr_now(NULL);

    /* Draw a cheap static half-open eye once directly to the LCD. */
    eye_canvas_t cv;
    if (canvas_open(&cv, sw, sh)) {
        rlp_eye_pose_t pose = { 0, 0, 135U, 256U };
        eye_colors_t col = theme_eye_colors();
        draw_eye_rows(&cv, BOOT_EYE_ROW0, BOOT_EYE_ROW1, BOOT_EYE_Y_CENTER, &pose, &col);
        free(cv.px);
    }
}

static eye_canvas_t s_idle;
static uint32_t     s_idle_t0, s_idle_last;

bool rlp_ui_idle_eye_begin(void) {
    if (s_idle.px) return true;
    lv_refr_now(NULL); /* Waits for the last picture */
    if (!canvas_open(&s_idle, lv_disp_get_hor_res(NULL), lv_disp_get_ver_res(NULL))) return false;
    lv_timer_pause(_lv_disp_get_refr_timer(NULL));
    s_idle_t0 = s_idle_last = lv_tick_get();
    return true;
}

void rlp_ui_idle_eye_frame(void) {
    const uint32_t now = lv_tick_get();
    if (!s_idle.px || now - s_idle_last < 60U) return;
    s_idle_last = now;
    rlp_eye_pose_t pose;
    rlp_eye_idle(now - s_idle_t0, &pose);
    const eye_colors_t col = theme_eye_colors();
    draw_eye_rows(&s_idle, 0, s_idle.rows, s_idle.rows * BOOT_CELL / 2, &pose, &col);
}

void rlp_ui_idle_eye_end(void) {
    if (!s_idle.px) return;
    free(s_idle.px);
    s_idle.px = NULL;
    lv_timer_resume(_lv_disp_get_refr_timer(NULL));
    lv_obj_invalidate(lv_scr_act());
    lv_obj_invalidate(lv_layer_top());
}

void rlp_ui_boot_update(uint8_t percent, const char *status_text) {
    if (!s_bar) return; /* Start without the boot screen */
    if (s_bar) set_bar(percent);
    if (s_lbl_status && status_text) {
        rlp_ui_text_sanitize(s_boot_scratch, sizeof(s_boot_scratch), status_text);
        lv_label_set_text(s_lbl_status, s_boot_scratch);
    }
    lv_refr_now(NULL);
}

void rlp_ui_boot_forget(void) {
    s_bar = NULL;
    s_lbl_status = NULL;
}

bool rlp_ui_boot_finish(void) {
    lv_coord_t sw = lv_disp_get_hor_res(NULL);
    lv_coord_t sh = lv_disp_get_ver_res(NULL);
    if (sw <= 0) sw = RLP_LCD_WIDTH;
    if (sh <= 0) sh = RLP_LCD_HEIGHT;

    eye_canvas_t cv;
    if (!canvas_open(&cv, sw, sh)) {
        lv_obj_invalidate(lv_scr_act());
        return false;
    }

    eye_colors_t col = theme_eye_colors();
    int64_t t0_us = esp_timer_get_time();
    int target_cy = sh / 2;
    bool done = false, boot = false;
    unsigned frames = 0;

    while (!done) {
        /* BOOT and a touch end it at once. */
        boot = rlp_hw_boot_btn_pressed();
        if (boot) break;
        if (rlp_touch_read(NULL, NULL)) break;

        uint32_t t_ms = (uint32_t)((esp_timer_get_time() - t0_us) / 1000LL);
        rlp_eye_pose_t pose;
        bool alive = rlp_eye_timeline(t_ms, &pose);

        if (t_ms < RLP_EYE_ZOOM_START_MS) {
            draw_eye_rows(&cv, BOOT_EYE_ROW0, BOOT_EYE_ROW1, BOOT_EYE_Y_CENTER, &pose, &col);
        } else {
            uint32_t z_len = RLP_EYE_DURATION_MS - RLP_EYE_ZOOM_START_MS;
            uint32_t z_t = (t_ms >= RLP_EYE_DURATION_MS) ? z_len : (t_ms - RLP_EYE_ZOOM_START_MS);
            int cy = BOOT_EYE_Y_CENTER + (int)(((int64_t)(target_cy - BOOT_EYE_Y_CENTER) * z_t) / z_len);
            draw_eye_rows(&cv, 0, cv.rows, cy, &pose, &col);
        }

        ++frames;
        if (!alive) {
            done = true;
            break;
        }

        /* Yield at least 1 tick per frame so TWDT stays fed; drop frames if slow. */
        int64_t spent_us = esp_timer_get_time() - (t0_us + (int64_t)t_ms * 1000LL);
        int64_t wait_ms = 20LL - (spent_us / 1000LL);
        if (wait_ms > 0) {
            TickType_t ticks = pdMS_TO_TICKS((uint32_t)wait_ms);
            vTaskDelay(ticks > 0 ? ticks : 1);
        } else {
            vTaskDelay(1);
        }
    }

    free(cv.px);
    rlp_log_event(RLP_LOG_INFO, "ui", "Boot animation: %u frames in %u ms%s", frames,
                  (unsigned)((esp_timer_get_time() - t0_us) / 1000LL), done ? "" : " (skipped)");
    lv_obj_invalidate(lv_scr_act());
    return boot;
}
