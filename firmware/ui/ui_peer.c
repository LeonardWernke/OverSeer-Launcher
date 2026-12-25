/*
 * Another board: sign in there, send it files, show and use its screen. See network_manager/peer.h.
 * Its picture goes straight to the display. LVGL only has a black page below it, and takes the touches.
 */
#include <stdio.h>
#include <string.h>
#include "display/ili9341_driver.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "network_manager/peer.h"
#include "ui_priv.h"

static rlp_peer_state_t s_shown;      /* What the page shows */
static char             s_file[RLP_FM_PATH_MAX + 1U]; /* Waits until we are signed in */
static rlp_peer_fit_t   s_fit;
static uint16_t         s_w, s_h;     /* Of the other screen */
static lv_obj_t        *s_msg;        /* On the black page */
static bool             s_msg_on;

static void open_page(void) { ui_open_view(RLP_VIEW_PEER); }

void ui_peer_send(const char *path) {
    snprintf(s_file, sizeof(s_file), "%s", path);
    open_page();
}

static void on_connect(lv_event_t *e) {
    (void)e;
    if (!g_ta_a) return;
    const esp_err_t err = rlp_peer_look(lv_textarea_get_text(g_ta_a));
    if (err == ESP_ERR_NOT_FOUND) ui_show_toast("Connect Wi-Fi first");
    else if (err == ESP_ERR_INVALID_ARG) ui_show_toast("Enter address, like 192.168.1.20");
    else if (err != ESP_OK) ui_show_toast("Busy: try again");
    else open_page();
}

static void on_pin(lv_event_t *e) {
    (void)e;
    if (!g_ta_a) return;
    if (rlp_peer_sign_in(lv_textarea_get_text(g_ta_a)) != ESP_OK) ui_show_toast("Need 6 to 12 digits");
    else open_page();
}

static void on_leave(lv_event_t *e) {
    (void)e;
    s_file[0] = '\0';
    rlp_peer_leave();
    open_page();
}

static void on_screen(lv_event_t *e) {
    (void)e;
    if (rlp_peer_screen(true) == ESP_OK) open_page();
}

static void on_send(lv_event_t *e) {
    (void)e;
    if (s_file[0] == '\0') return ui_open_view(RLP_VIEW_FILES);
    if (rlp_peer_send(s_file) == ESP_OK) s_file[0] = '\0';
    open_page();
}

static void on_cancel(lv_event_t *e) {
    (void)e;
    rlp_peer_cancel();
}

static void on_touch(lv_event_t *e) {
    lv_indev_t *in = lv_indev_get_act();
    if (!in || s_w == 0U || s_fit.w == 0U || s_fit.h == 0U) return;
    static uint16_t s_x, s_y;
    static int64_t  s_at;
    const lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) return rlp_peer_touch(false, s_x, s_y);
    if (c != LV_EVENT_PRESSED && c != LV_EVENT_PRESSING) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    const int x = ((int)p.x - s_fit.x) * s_w / s_fit.w, y = ((int)p.y - s_fit.y) * s_h / s_fit.h;
    const uint16_t nx = (uint16_t)LV_CLAMP(0, x, s_w - 1), ny = (uint16_t)LV_CLAMP(0, y, s_h - 1);
    const int64_t now = esp_timer_get_time();
    /* A finger that rests is told once a second, or the other board takes it for gone */
    if (c == LV_EVENT_PRESSING && nx == s_x && ny == s_y && now - s_at < 1000000) return;
    s_x = nx;
    s_y = ny;
    s_at = now;
    rlp_peer_touch(true, nx, ny);
}

static void render_view(void) {
    lv_obj_t *scr = lv_scr_act();
    lv_obj_clean(scr);
    ui_clear_refs();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0), 0);
    lv_obj_t *o = lv_obj_create(scr);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, ui_disp_w(), ui_disp_h());
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(o, on_touch, LV_EVENT_ALL, NULL);
    s_msg = ui_label(scr, 10, ui_disp_h() / 2 - 20, ui_disp_w() - 20, &lv_font_montserrat_14, UI_WHITE,
                     "Loading.\nTo leave, press BOOT on this board.");
    lv_label_set_long_mode(s_msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_msg, LV_TEXT_ALIGN_CENTER, 0);
    s_msg_on = true;
    s_w = 0;
}

void ui_render_peer(void) {
    rlp_peer_status_t st;
    rlp_peer_get(&st);
    s_shown = st.state;
    if (st.state == RLP_PEER_SCREEN) return render_view();

    const ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Other board", RLP_VIEW_SETTINGS, true, &cw, &ch);
    const lv_coord_t bh = ui_btn_h(), bw = 92, iw = cw - bw - UI_GAP;
    const char *name = strrchr(s_file, '/');
    name = name ? name + 1 : s_file;

    if (st.state == RLP_PEER_IDLE || st.state == RLP_PEER_FAILED) {
        char host[RLP_PEER_HOST_MAX];
        if (st.host[0]) snprintf(host, sizeof(host), "%s", st.host);
        else rlp_peer_last_host(host);
        g_ta_a = ui_input(body, 0, 4, iw, bh, "Its address", host, false);
        ui_btn_accent(body, cw - bw, 4, bw, bh, "Connect", on_connect, NULL);
        lv_obj_t *l = ui_label(body, 0, bh + 8, cw, &lv_font_montserrat_12, st.msg[0] ? p.text : p.muted,
                               st.msg[0] ? st.msg : "It needs Web access on.");
        ui_one_line(l, &lv_font_montserrat_12);
        g_kb = ui_attach_kb(true, on_connect, NULL);
        lv_keyboard_set_textarea(g_kb, g_ta_a);
        return;
    }
    if (st.state == RLP_PEER_ASK_PIN) {
        g_ta_a = ui_input(body, 0, 4, iw, bh, "PIN of the other board", "", true);
        ui_btn_accent(body, cw - bw, 4, bw, bh, "Sign in", on_pin, NULL);
        if (st.msg[0]) snprintf(g_ui_fmt, sizeof(g_ui_fmt), "%s  %s", st.msg, st.known ? "" : st.fp);
        else if (st.known) snprintf(g_ui_fmt, sizeof(g_ui_fmt), "The same board as last time.");
        else snprintf(g_ui_fmt, sizeof(g_ui_fmt), "First compare, on its Web access page: %s", st.fp);
        lv_obj_t *l = ui_label(body, 0, bh + 6, cw, &lv_font_montserrat_12, p.text, g_ui_fmt);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        g_kb = ui_attach_kb(true, on_pin, on_leave);
        lv_keyboard_set_textarea(g_kb, g_ta_a);
        return;
    }
    if (st.state == RLP_PEER_SENDING) {
        ui_progress_card(body, cw, ch - 12, st.host, "Sending", st.total ? (uint8_t)((uint64_t)st.done * 100U / st.total) : 0U,
                         st.done / 1024U, st.total / 1024U, "", "Cancel", on_cancel, true);
        return;
    }

    lv_obj_t *l = ui_label(body, 0, 6, cw, &lv_font_montserrat_14, p.text, st.host);
    ui_one_line(l, &lv_font_montserrat_14);
    const bool ready = st.state == RLP_PEER_READY;
    if (ready && !st.msg[0] && s_file[0]) snprintf(g_ui_fmt, sizeof(g_ui_fmt), "File: %s", name);
    else snprintf(g_ui_fmt, sizeof(g_ui_fmt), "%s", !ready ? "Connecting..." : st.msg[0] ? st.msg : "Connected");
    l = ui_label(body, 0, 28, cw, &lv_font_montserrat_12, p.muted, "");
    ui_set_san(l, g_ui_fmt);
    ui_one_line(l, &lv_font_montserrat_12);
    lv_coord_t y = 52;
    if (ready) {
        ui_btn_accent(body, 0, y, cw, bh, s_file[0] ? "Send the file" : "Choose a file to send", on_send, NULL);
        y += bh + UI_GAP;
        ui_btn_surface(body, 0, y, cw, bh, "Show its screen", on_screen, NULL);
        y += bh + UI_GAP;
    }
    ui_btn_surface(body, 0, y, cw, bh, "Disconnect", on_leave, NULL);
}

static void draw(const rlp_peer_band_t *b) {
    if (b->w != s_w || b->h != s_h) {
        s_w = b->w;
        s_h = b->h;
        s_fit = rlp_peerl_fit(s_w, s_h, (uint16_t)rlp_lcd_width(), (uint16_t)rlp_lcd_height());
        if (!s_msg_on) lv_obj_invalidate(lv_scr_act()); /* It turned: black borders again */
    }
    if (s_msg_on) {
        lv_label_set_text_static(s_msg, "");
        s_msg_on = false;
    }
    lv_refr_now(NULL); /* Nothing of LVGL may come later and cover the picture */
    if (s_fit.w == s_w && s_fit.h == s_h) {
        rlp_lcd_flush_rect(s_fit.x, s_fit.y + b->y, s_fit.x + s_w - 1, s_fit.y + b->y + b->lines - 1, (const uint16_t *)(const void *)b->px);
        return;
    }
    static uint16_t line[RLP_PEER_W_MAX];
    /* Every line of the display whose source line is in this band */
    for (uint32_t y = ((uint32_t)b->y * s_fit.h + s_h - 1U) / s_h; y < s_fit.h && y * s_h / s_fit.h < (uint32_t)b->y + b->lines; ++y) {
        const uint16_t *src = (const uint16_t *)(const void *)b->px + (y * s_h / s_fit.h - b->y) * s_w;
        for (uint32_t x = 0; x < s_fit.w; ++x) line[x] = src[x * s_w / s_fit.w];
        rlp_lcd_flush_rect(s_fit.x, s_fit.y + (int)y, s_fit.x + s_fit.w - 1, s_fit.y + (int)y, line);
    }
}

static uint8_t s_live; /* State of the other screen that is shown */

bool ui_peer_viewing(void) { return g_view == RLP_VIEW_PEER && s_shown == RLP_PEER_SCREEN; }

/* One part of the picture comes every few ms. The loop goes back in between, so that touches get through. */
void ui_peer_draw(void) {
    if (!ui_peer_viewing()) return;
    rlp_peer_band_t b;
    int64_t last = esp_timer_get_time();
    const int64_t end = last + 60000;
    while (esp_timer_get_time() < end) {
        if (rlp_peer_band_take(&b)) {
            draw(&b);
            rlp_peer_band_give();
            ui_note_activity();
            s_live = RLP_LIVE_ON;
            last = esp_timer_get_time();
        } else if (esp_timer_get_time() - last > 8000) {
            return;
        } else {
            vTaskDelay(1);
        }
    }
}

void ui_peer_tick(void) {
    static int64_t s_next;
    if (g_view != RLP_VIEW_PEER) {
        if (s_shown == RLP_PEER_SCREEN) rlp_peer_screen(false); /* The lock screen, for example, came over it */
        s_shown = RLP_PEER_IDLE;
        return;
    }
    if (esp_timer_get_time() < s_next) return;
    s_next = esp_timer_get_time() + 200000;
    rlp_peer_status_t st;
    rlp_peer_get(&st);
    if (st.state != s_shown) return open_page();
    if (st.state == RLP_PEER_SENDING) {
        ui_note_activity();
        if (g_prog_bar) ui_bar_set(g_prog_bar, st.total ? (unsigned)((uint64_t)st.done * 100U / st.total) : 0U);
        if (g_prog_kb) lv_label_set_text_fmt(g_prog_kb, "%lu / %lu KB", (unsigned long)(st.done / 1024U), (unsigned long)(st.total / 1024U));
    } else if (st.state == RLP_PEER_SCREEN && st.live != s_live) {
        s_live = st.live;
        if (st.live != RLP_LIVE_ON) { /* What was there must not stay */
            lv_label_set_text_static(s_msg, st.live == RLP_LIVE_ASLEEP    ? "The other screen is dark. Tap to wake it up."
                                            : st.live == RLP_LIVE_PRIVATE ? "Hidden: a password is being typed there."
                                                                          : "The other board is busy.");
            s_msg_on = true;
            lv_obj_invalidate(lv_scr_act());
        }
    }
}
