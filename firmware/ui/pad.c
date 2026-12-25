#include "pad.h"

#include "board.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "hardware_manager/hardware_manager.h"
#include "live_view.h"
#include "logging_manager/logging_manager.h"
#include "pad_logic.h"
#include "system_manager/system_manager.h"
#include "touchscreen/cap_touch.h"
#include "ui_priv.h"

#define SPOTS     72U
#define PRESS_MS  80U
#define LOOK_MS   150U
#define KEYS_MS   30U
#define KEYS_ADDR 0x55
#define HINT      "BOOT: short = next, hold = press, hold longer = back"
#define STEPS     2 /* Pulses of the trackball for one move */

static bool            s_dead_touch, s_shown, s_armed;
static rlp_view_t      s_view;
static rlp_pad_btn_t   s_btn;
static rlp_pad_spot_t  s_spots[SPOTS];
static size_t          s_n;
static rlp_pad_spot_t  s_at;
static bool            s_down;
static uint32_t        s_down_ms, s_look_ms;
static lv_obj_t       *s_ring;

/* ---- What can be pressed ---- */

static bool on_top(lv_obj_t *obj, lv_point_t p) {
    lv_obj_t *hit = lv_indev_search_obj(lv_layer_sys(), &p);
    if (!hit) hit = lv_indev_search_obj(lv_layer_top(), &p);
    if (!hit) hit = lv_indev_search_obj(lv_scr_act(), &p);
    return hit == obj;
}

static void add(lv_obj_t *obj, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h) {
    const lv_point_t p = { x, y };
    if (s_n >= SPOTS || x < 0 || y < 0 || x >= ui_disp_w() || y >= ui_disp_h() || !on_top(obj, p)) return;
    s_spots[s_n++] = (rlp_pad_spot_t){ x, y, w, h };
}

static lv_obj_tree_walk_res_t visit(lv_obj_t *obj, void *user) {
    (void)user;
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return LV_OBJ_TREE_WALK_SKIP_CHILDREN;
    if (!lv_obj_has_flag(obj, LV_OBJ_FLAG_CLICKABLE) || lv_obj_has_state(obj, LV_STATE_DISABLED)) return LV_OBJ_TREE_WALK_NEXT;
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    if (lv_obj_has_class(obj, &lv_btnmatrix_class)) { /* The keys of the keyboard on the screen */
        const lv_btnmatrix_t *m = (const lv_btnmatrix_t *)obj;
        for (uint16_t i = 0; i < m->btn_cnt; ++i) {
            if (lv_btnmatrix_has_btn_ctrl(obj, i, LV_BTNMATRIX_CTRL_HIDDEN)) continue;
            const lv_area_t *b = &m->button_areas[i];
            add(obj, (lv_coord_t)(a.x1 + (b->x1 + b->x2) / 2), (lv_coord_t)(a.y1 + (b->y1 + b->y2) / 2),
                lv_area_get_width(b), lv_area_get_height(b));
        }
    } else if (lv_obj_has_class(obj, &lv_slider_class)) {
        const lv_coord_t w = lv_area_get_width(&a), y = (lv_coord_t)((a.y1 + a.y2) / 2);
        for (int i = 0; i < 5; ++i) add(obj, (lv_coord_t)(a.x1 + 2 + (w - 5) * i / 4), y, 20, 20);
    } else if (obj->spec_attr && obj->spec_attr->event_dsc_cnt > 0U && !lv_obj_has_flag(obj, LV_OBJ_FLAG_USER_1)) { /* Plain areas do nothing */
        add(obj, (lv_coord_t)((a.x1 + a.x2) / 2), (lv_coord_t)((a.y1 + a.y2) / 2), lv_area_get_width(&a), lv_area_get_height(&a));
    }
    return LV_OBJ_TREE_WALK_NEXT;
}

static void look(void) {
    s_n = 0;
    lv_obj_tree_walk(lv_scr_act(), visit, NULL);
    lv_obj_tree_walk(lv_layer_top(), visit, NULL);
    rlp_pad_sort(s_spots, s_n);
}

static void ring_at(void) {
    if (!s_ring) {
        s_ring = lv_obj_create(lv_layer_sys());
        lv_obj_clear_flag(s_ring, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_opa(s_ring, LV_OPA_TRANSP, 0);
        lv_obj_set_style_radius(s_ring, 0, 0);
    }
    if (!s_shown || s_n == 0U) {
        lv_obj_add_flag(s_ring, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    /* Around the whole button. Thick and in the accent colour: letting go presses it. */
    const ui_palette_t p = ui_pal();
    int x1 = s_at.x - s_at.w / 2 - 3, y1 = s_at.y - s_at.h / 2 - 3, x2 = x1 + s_at.w + 6, y2 = y1 + s_at.h + 6;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > ui_disp_w()) x2 = ui_disp_w();
    if (y2 > ui_disp_h()) y2 = ui_disp_h();
    lv_obj_set_style_border_width(s_ring, s_armed ? 6 : 3, 0);
    lv_obj_set_style_border_color(s_ring, lv_color_hex(s_armed ? p.accent : p.text), 0);
    lv_obj_set_pos(s_ring, (lv_coord_t)x1, (lv_coord_t)y1);
    lv_obj_set_size(s_ring, (lv_coord_t)(x2 - x1), (lv_coord_t)(y2 - y1));
    lv_obj_clear_flag(s_ring, LV_OBJ_FLAG_HIDDEN);
}

/* Screens are rebuilt all the time: the selection is a position, and goes to the closest button. On another screen it
 * begins below the title bar. */
static size_t refresh(void) {
    look();
    if (s_n == 0U) return 0;
    size_t i = rlp_pad_nearest(s_spots, s_n, s_at);
    if (g_view != s_view) {
        s_view = g_view;
        for (i = 0; i + 1U < s_n && s_spots[i].y < ui_hdr_h(); ++i) {}
    }
    s_at = s_spots[i];
    return i;
}

static void active(void) {
    rlp_live_panel_touched(); /* Somebody is at the board */
    ui_note_activity();
    ui_autostart_cancel();
}

static void go_to(size_t i) {
    if (i < s_n) s_at = s_spots[i];
    s_shown = true;
    ring_at();
}

static void press(uint32_t now) {
    if (refresh(), s_n == 0U) return;
    if (!s_shown) { /* The first press only shows where the frame is */
        go_to(SPOTS);
        return;
    }
    s_down = true;
    s_down_ms = now;
}

/* ---- T-Deck ---- */

static const struct { int8_t pin; uint8_t dir; } kBall[4] = {
    { 1, RLP_PAD_LEFT }, { 2, RLP_PAD_RIGHT }, { 3, RLP_PAD_UP }, { 15, RLP_PAD_DOWN },
};
static volatile uint32_t       s_pulses[4];
static uint32_t                s_seen[4];
static i2c_master_dev_handle_t s_keys;
static uint32_t                s_keys_ms;

static void on_pulse(void *arg) { s_pulses[(uintptr_t)arg]++; }

static void deck_init(void) {
    const esp_err_t err = gpio_install_isr_service(0);
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
        for (size_t i = 0; i < 4U; ++i) {
            const gpio_config_t cfg = {
                .pin_bit_mask = 1ULL << kBall[i].pin,
                .mode = GPIO_MODE_INPUT,
                .pull_up_en = GPIO_PULLUP_ENABLE,
                .intr_type = GPIO_INTR_ANYEDGE,
            };
            gpio_config(&cfg);
            gpio_isr_handler_add(kBall[i].pin, on_pulse, (void *)(uintptr_t)i);
        }
    }
    i2c_master_bus_handle_t bus = rlp_cap_bus();
    const i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = KEYS_ADDR, .scl_speed_hz = 100000,
    };
    if (!bus || i2c_master_bus_add_device(bus, &dev, &s_keys) != ESP_OK) s_keys = NULL;
    rlp_log_event(RLP_LOG_INFO, "pad", "Trackball and keyboard%s", s_keys ? "" : ": no bus");
}

static void deck_poll(uint32_t now) {
    for (size_t i = 0; i < 4U; ++i) {
        const uint32_t p = s_pulses[i];
        if ((uint32_t)(p - s_seen[i]) < STEPS) continue;
        s_seen[i] = p;
        for (size_t k = 0; k < 4U; ++k) if (k != i) s_seen[k] = s_pulses[k]; /* A slanted roll counts once */
        active();
        const size_t cur = refresh();
        go_to(s_n > 0U ? rlp_pad_move(s_spots, s_n, cur, (rlp_pad_dir_t)kBall[i].dir) : 0U);
        break;
    }
    if (!s_keys || (uint32_t)(now - s_keys_ms) < KEYS_MS) return;
    s_keys_ms = now;
    uint8_t key = 0;
    if (i2c_master_receive(s_keys, &key, 1, 10) != ESP_OK || key == 0U) return;
    if (key == 10U) key = 13U;
    if (key != 8U && key != 13U && (key < 32U || key > 126U)) return;
    rlp_live_panel_touched();
    if (ui_text_open() || ui_screen_asleep()) ui_key(key);
    else if (key == 13U) {
        active();
        press(now);
    } else if (key == 8U) ui_key(27U); /* Back */
}

/* ---- All boards ---- */

/* The frame stays. Otherwise BOOT is the off switch of the display until somebody holds it. */
static bool always(void) {
    return s_dead_touch || g_board.touch == RLP_TOUCH_NONE || rlp_sys_get_state() != RLP_SYS_RUNNING ||
           rlp_pref_get(RLP_PREF_BOOT_CTRL) != 0U;
}

static void show(bool on) {
    if (s_shown == on) return;
    s_shown = on;
    if (on) refresh();
    ring_at();
}

void rlp_pad_init(bool touch_ok) {
    s_dead_touch = !touch_ok;
    rlp_pad_swallow(); /* Held since the start: not meant for us */
    if (g_board.keys) deck_init();
}

void rlp_pad_swallow(void) { s_btn.down = s_btn.spent = s_btn.all = rlp_hw_boot_btn_pressed(); }

void rlp_pad_panel_touched(void) {
    if (s_shown && !always()) show(false);
}

static void on_button(rlp_pad_act_t act, uint32_t now) {
    const bool counting = g_autostart_active;
    active();
    if (act == RLP_PAD_CAL) {
        ui_calibrate_soon();
    } else if (counting && act != RLP_PAD_BACK) {
        /* It only stopped the countdown */
    } else if (act == RLP_PAD_PRESS) {
        press(now);
    } else if (act == RLP_PAD_BACK) {
        ui_key(27U);
    } else if (!s_shown) {
        ui_sleep_now();
    } else {
        const size_t cur = refresh();
        go_to(s_n > 0U ? (cur + 1U) % s_n : 0U);
    }
}

void rlp_pad_poll(void) {
    const uint32_t now = lv_tick_get();
    if (s_down && (uint32_t)(now - s_down_ms) >= PRESS_MS) {
        s_down = false;
        s_look_ms = now;
    }
    if (ui_screen_asleep()) {
        rlp_pad_swallow(); /* This press only wakes the display (rlp_app_ui_tick) */
        show(false);
    } else if (!s_down) {
        if (!s_shown && always()) show(true);
        const rlp_pad_act_t act = rlp_pad_button(&s_btn, rlp_hw_boot_btn_pressed(), now, g_board.keys);
        if (act != RLP_PAD_NOTHING) on_button(act, now);
        const bool armed = rlp_pad_armed(&s_btn, now);
        if (armed && !s_shown) { /* From now on BOOT moves and presses, until a finger touches the screen */
            s_btn.spent = true;
            active();
            show(true);
            ui_show_toast(HINT);
        } else if (armed != s_armed) {
            s_armed = armed;
            ring_at();
        }
    }
    if (g_board.keys && !s_down) deck_poll(now);
    if (s_shown && !s_down && (uint32_t)(now - s_look_ms) >= LOOK_MS) {
        s_look_ms = now;
        refresh();
        ring_at();
    }
}

bool rlp_pad_pointer(int16_t *x, int16_t *y) {
    if (!s_down) return false;
    *x = s_at.x;
    *y = s_at.y;
    return true;
}

bool rlp_pad_is_down(void) { return s_down; }

void rlp_pad_hint(void) {
    if (g_board.keys ? g_board.touch == RLP_TOUCH_NONE : always()) ui_show_toast(g_board.keys ? "No touch: use ball and keys" : HINT);
}
