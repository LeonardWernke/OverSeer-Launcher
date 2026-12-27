/* Files over USB: the question whether the computer may, and what runs. See storage_manager/usb_files.h. */
#include "storage_manager/usb_files.h"
#include "ui_priv.h"

static rlp_usbf_state_t s_shown;

static void on_answer(lv_event_t *e) {
    rlp_usbf_allow(lv_event_get_user_data(e) != NULL);
    ui_open_view(lv_event_get_user_data(e) ? RLP_VIEW_USB : ui_home_view());
}

static void on_stop(lv_event_t *e) {
    (void)e;
    rlp_usbf_stop();
    ui_open_view(ui_home_view());
}

void ui_render_usb(void) {
    const ui_palette_t p = ui_pal();
    lv_coord_t cw, ch;
    lv_obj_t *body = ui_frame("Files over USB", ui_home_view(), true, &cw, &ch);
    const lv_coord_t bh = ui_btn_h(), y = ch - bh - 6, half = (cw - UI_GAP) / 2;
    s_shown = rlp_usbf_state();
    if (s_shown == RLP_USBF_ASKING) {
        ui_label(body, 0, 4, cw, &lv_font_montserrat_14, p.text, "A computer on the USB cable wants to read and change the files on the SD card.");
        ui_btn_surface(body, 0, y, half, bh, "No", on_answer, NULL);
        ui_btn_accent(body, half + UI_GAP, y, half, bh, "Allow", on_answer, (void *)1);
    } else {
        ui_label(body, 0, 4, cw, &lv_font_montserrat_14, p.text, "The computer on the USB cable can use the files on the SD card.");
        ui_btn_surface(body, 0, y, cw, bh, "Stop", on_stop, NULL);
    }
}

bool ui_usb_back(void) { /* Leaving the question is a no */
    rlp_usbf_allow(false);
    return false;
}

void ui_usb_tick(void) {
    const rlp_usbf_state_t st = rlp_usbf_state();
    if (st == RLP_USBF_OFF || st == RLP_USBF_REFUSED) {
        if (g_view == RLP_VIEW_USB && s_shown != RLP_USBF_OFF) ui_open_view(ui_home_view());
        s_shown = RLP_USBF_OFF;
        return;
    }
    if (g_autostart_active) ui_autostart_cancel();
    ui_note_activity();
    if (st == RLP_USBF_ASKING && g_view != RLP_VIEW_USB && g_view != RLP_VIEW_INSTALL && g_view != RLP_VIEW_DESTRUCT) ui_open_view(RLP_VIEW_USB);
    else if (g_view == RLP_VIEW_USB && st != s_shown) ui_open_view(RLP_VIEW_USB);
}
