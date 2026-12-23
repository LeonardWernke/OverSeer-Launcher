#include "live_view.h"

#include <string.h>
#include "display/ili9341_driver.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "ui_priv.h"
#include "web_ui/live_logic.h"

#define BAND_HEAD  4U
#define WATCHED_US 5000000LL /* Without a request for this long nobody watches */
#define WAIT_MS    1000U

typedef enum { JOB_NONE = 0, JOB_ASKED, JOB_WORKING, JOB_DONE } job_t;

/* One request at a time: the web server has one task. */
static struct {
    volatile job_t   job;
    bool             pixels;   /* False: only the state */
    uint8_t         *buf;
    size_t           cap, len;
    uint8_t          band;
    rlp_live_state_t state;
} s_rq;

static portMUX_TYPE      s_mux = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t s_done;
static uint64_t          s_dirty;
static volatile int64_t  s_watched_until;
static bool              s_capture;
static lv_area_t         s_want;
static rlp_live_input_t  s_in;
static bool              s_from_web;

void rlp_live_init(void) {
    if (!s_done) s_done = xSemaphoreCreateBinary();
}

static void drop_input(void);
static bool watched(void) { return esp_timer_get_time() < s_watched_until; }

/* ---- UI task ---- */

bool rlp_live_flush(const lv_area_t *a, const lv_color_t *px) {
    if (s_capture) {
        /* The band is as wide as the screen and fits the draw buffer, so it comes in one piece. */
        if (a->x1 == s_want.x1 && a->x2 == s_want.x2 && a->y1 == s_want.y1 && a->y2 == s_want.y2) {
            const size_t n = (size_t)lv_area_get_size(a);
            const size_t len = rlp_live_pack((const uint8_t *)px, n, s_rq.buf + BAND_HEAD, s_rq.cap - BAND_HEAD);
            if (len > 0U && len <= UINT16_MAX) {
                s_rq.buf[0] = (uint8_t)(a->y1 / (int)RLP_LIVE_LINES);
                s_rq.buf[1] = (uint8_t)lv_area_get_height(a);
                s_rq.buf[2] = (uint8_t)len;
                s_rq.buf[3] = (uint8_t)(len >> 8);
                s_rq.len = BAND_HEAD + len;
            }
        }
        return true;
    }
    if (watched()) {
        const uint64_t bits = rlp_live_bands(a->y1, a->y2);
        portENTER_CRITICAL(&s_mux);
        s_dirty |= bits;
        portEXIT_CRITICAL(&s_mux);
    }
    return false;
}

static void capture(void) {
    lv_disp_t *d = lv_disp_get_default();
    const lv_coord_t w = lv_disp_get_hor_res(d), h = lv_disp_get_ver_res(d);
    s_want.x1 = 0;
    s_want.x2 = (lv_coord_t)(w - 1);
    s_want.y1 = (lv_coord_t)(s_rq.band * RLP_LIVE_LINES);
    s_want.y2 = (lv_coord_t)LV_MIN(s_want.y1 + (lv_coord_t)RLP_LIVE_LINES, h) - 1;
    if (s_want.y1 >= h) return;
    lv_refr_now(d); /* What is due goes to the display first */
    portENTER_CRITICAL(&s_mux);
    s_dirty &= ~((uint64_t)1 << s_rq.band);
    portEXIT_CRITICAL(&s_mux);
    s_capture = true;
    _lv_inv_area(d, &s_want);
    lv_refr_now(d);
    s_capture = false;
}

void rlp_live_service(void) {
    if (s_in.count > 0U) {
        portENTER_CRITICAL(&s_mux);
        const uint8_t key = rlp_live_next_key(&s_in);
        portEXIT_CRITICAL(&s_mux);
        if (key != 0U) {
            s_from_web = true;
            ui_live_key(key);
        }
    }
    if (s_rq.job != JOB_ASKED) return;
    portENTER_CRITICAL(&s_mux);
    const bool go = s_rq.job == JOB_ASKED;
    if (go) s_rq.job = JOB_WORKING;
    portEXIT_CRITICAL(&s_mux);
    if (!go) return;
    s_rq.len = 0;
    s_rq.state = ui_live_state();
    if (s_rq.pixels && s_rq.state == RLP_LIVE_ON) capture();
    s_rq.job = JOB_DONE;
    xSemaphoreGive(s_done);
}

bool rlp_live_pointer(int16_t *x, int16_t *y) {
    if (!ui_live_input_ok()) {
        drop_input();
        return false;
    }
    portENTER_CRITICAL(&s_mux);
    const bool any = s_in.count > 0U || s_in.down;
    if (any) rlp_live_step(&s_in, lv_tick_get());
    const bool down = s_in.down;
    *x = s_in.x;
    *y = s_in.y;
    portEXIT_CRITICAL(&s_mux);
    if (down) s_from_web = true;
    return down;
}

void rlp_live_panel_touched(void) {
    s_from_web = false;
    drop_input();
}

static void drop_input(void) {
    portENTER_CRITICAL(&s_mux);
    s_in.count = 0;
    s_in.down = false;
    portEXIT_CRITICAL(&s_mux);
}

bool rlp_live_is_down(void) { return s_in.down; }
bool rlp_live_from_web(void) { return s_from_web; }

/* ---- Web server task ---- */

static rlp_live_state_t ask(bool pixels) {
    if (!s_done) return RLP_LIVE_BUSY;
    xSemaphoreTake(s_done, 0);
    s_rq.pixels = pixels;
    s_rq.len = 0;
    s_rq.job = JOB_ASKED;
    if (xSemaphoreTake(s_done, pdMS_TO_TICKS(WAIT_MS)) != pdTRUE) {
        portENTER_CRITICAL(&s_mux);
        const bool never = s_rq.job == JOB_ASKED;
        if (never) s_rq.job = JOB_NONE;
        portEXIT_CRITICAL(&s_mux);
        if (never) return RLP_LIVE_BUSY;
        xSemaphoreTake(s_done, portMAX_DELAY); /* It writes to the buffer right now */
    }
    s_rq.job = JOB_NONE;
    return s_rq.state;
}

rlp_live_state_t rlp_live_open(bool all, uint16_t *w, uint16_t *h) {
    const bool was = watched();
    s_watched_until = esp_timer_get_time() + WATCHED_US;
    *w = rlp_lcd_width();
    *h = rlp_lcd_height();
    if (all || !was) {
        portENTER_CRITICAL(&s_mux);
        s_dirty = UINT64_MAX;
        portEXIT_CRITICAL(&s_mux);
    }
    return ask(false);
}

size_t rlp_live_band_max(uint16_t w) { return BAND_HEAD + RLP_LIVE_PACK_MAX((size_t)w * RLP_LIVE_LINES); }

size_t rlp_live_next_band(uint8_t *buf, size_t cap) {
    portENTER_CRITICAL(&s_mux);
    const uint64_t due = s_dirty & rlp_live_all(rlp_lcd_height());
    portEXIT_CRITICAL(&s_mux);
    if (due == 0U) return 0;
    s_rq.buf = buf;
    s_rq.cap = cap;
    s_rq.band = (uint8_t)__builtin_ctzll(due);
    return ask(true) == RLP_LIVE_ON ? s_rq.len : 0U;
}

static void push(const rlp_live_ev_t *ev) {
    portENTER_CRITICAL(&s_mux);
    rlp_live_push(&s_in, ev);
    portEXIT_CRITICAL(&s_mux);
}

void rlp_live_send_pointer(bool down, int x, int y) {
    const int w = rlp_lcd_width(), h = rlp_lcd_height();
    const rlp_live_ev_t ev = {
        .type = down ? RLP_LIVE_EV_DOWN : RLP_LIVE_EV_UP,
        .x = (int16_t)(x < 0 ? 0 : x >= w ? w - 1 : x),
        .y = (int16_t)(y < 0 ? 0 : y >= h ? h - 1 : y),
    };
    push(&ev);
}

void rlp_live_send_key(int key) {
    if (!rlp_live_key_ok(key)) return;
    const rlp_live_ev_t ev = { .type = RLP_LIVE_EV_KEY, .key = (uint8_t)key };
    push(&ev);
}
