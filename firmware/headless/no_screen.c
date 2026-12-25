/* What the core asks from a display, on a board that has none. The messages go to the log. */
#include <stdio.h>
#include <string.h>
#include "app_manager/app_prefs.h"
#include "app_ui.h"
#include "board.h"
#include "display/ili9341_driver.h"
#include "hardware_manager/board_find.h"
#include "headless.h"
#include "console_logic.h"
#include "logging_manager/logging_manager.h"

static bool s_halted;
bool rlp_headless_halted(void) { return s_halted; }

void rlp_app_ui_show_wiping(const char *msg) { rlp_log_event(RLP_LOG_WARN, "wipe", "%s", msg ? msg : ""); }

/* As with a screen: after a failed wipe nothing goes on by itself. */
void rlp_app_ui_show_wipe_error(const char *msg) {
    s_halted = true;
    if (msg) rlp_log_event(RLP_LOG_ERR, "wipe", "%s", msg);
}

void rlp_app_ui_show_move_home(uint8_t pct, const char *msg) {
    static uint8_t s_step = 0xFFU;
    if (pct / 25U == s_step) return;
    s_step = (uint8_t)(pct / 25U);
    printf("%s %u %%\n", msg ? msg : "", (unsigned)pct);
}

void rlp_app_ui_request_refresh(void) {}
void rlp_app_ui_request_display_sync(void) {}

bool rlp_lcd_is_upright(void) { return false; }
void rlp_lcd_keep_light(void) {}
bool rlp_lcd_is_sleeping(void) { return false; }
void rlp_lcd_set_sleep(bool sleep_on) { (void)sleep_on; }
void rlp_lcd_set_brightness(uint8_t brightness) { (void)brightness; }

void rlp_board_probe(void) { rlp_board_use(0, RLP_TOUCH_NONE); }

void rlp_board_card_pins(void) {
    int8_t p[4];
    if (!rlp_con_unpack_pins(rlp_pref_get(RLP_PREF_SD_PINS), RLP_IS_S3, p)) return;
    g_board.sd_sck = p[0];
    g_board.sd_miso = p[1];
    g_board.sd_mosi = p[2];
    g_board.sd_cs = p[3];
}
