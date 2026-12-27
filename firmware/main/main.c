#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "app_manager/app_download.h"
#include "app_manager/app_install.h"
#include "app_manager/app_prefs.h"
#include "app_manager/app_space.h"
#include "app_manager/sd_files.h"
#include "app_ui.h"
#include "board.h"
#include "boot/ui_boot.h"
#include "configuration_manager/configuration_manager.h"
#include "diagnostics_manager/diagnostics_manager.h"
#include "diagnostics_manager/crash_report.h"
#include "display/ili9341_driver.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "github_manager/github_manager.h"
#include "hardware_manager/board_find.h"
#include "hardware_manager/hardware_manager.h"
#include "logging_manager/logging_manager.h"
#include "live_view.h"
#include "pad.h"
#include "pad_logic.h"
#include "lvgl.h"
#include "network_manager/http_stream.h"
#include "network_manager/network_manager.h"
#include "rlp_brand.h"
#include "rlp_version.h"
#include "storage_manager/launcher_backup.h"
#include "storage_manager/sd_firmware.h"
#include "storage_manager/storage_manager.h"
#include "storage_manager/usb_files.h"
#include "system_manager/boot_logic.h"
#include "system_manager/clock.h"
#include "system_manager/flash_boost.h"
#include "system_manager/destruct.h"
#include "system_manager/system_manager.h"
#include "touchscreen/xpt2046_driver.h"
#include "update_manager/crypto_verify.h"
#include "update_manager/ota_txn.h"
#include "update_manager/update_manager.h"
#include "vault/vault_board.h"
#include "web_ui/web_server.h"

#define LVGL_BUF_LINES 12
#define RLP_UI_PRIO    6 /* Above every worker task, so jobs do not freeze the screen */

#if defined(RLP_DRILL_FAIL_GATE) || defined(RLP_DRILL_CRASH)
#if defined(RLP_DRILL_FAIL_GATE) && defined(RLP_DRILL_CRASH)
#error "Define only one of RLP_DRILL_FAIL_GATE or RLP_DRILL_CRASH"
#endif
#include <stdlib.h>
__attribute__((used, section(".rodata.rlp_drill")))
static const char k_rlp_drill_marker[] = "RLP_DRILL_BUILD";
#endif

static lv_disp_draw_buf_t s_draw_buf;
static lv_disp_drv_t      s_disp_drv;
static lv_indev_drv_t     s_indev_drv;

static void lv_flush_done(void *drv) { lv_disp_flush_ready((lv_disp_drv_t *)drv); }

static void lv_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p) {
    if (rlp_live_flush(area, color_p)) {
        lv_disp_flush_ready(drv);
        return;
    }
    rlp_lcd_flush_async(area->x1, area->y1, area->x2, area->y2, (const uint16_t *)color_p,
                        lv_flush_done, drv);
}

static void lv_touch_cb(lv_indev_drv_t *drv, lv_indev_data_t *data) {
    (void)drv;
    int16_t x = 0, y = 0;
    bool panel = rlp_touch_read(&x, &y);
    if (panel) {
        rlp_live_panel_touched();
        rlp_pad_panel_touched();
    }
    if (rlp_pref_get(RLP_PREF_STEADY)) {
        static rlp_pad_steady_t s_steady;
        static int16_t          s_x, s_y;
        if (panel) {
            s_x = x;
            s_y = y;
        }
        panel = rlp_pad_steady(&s_steady, panel, lv_tick_get());
        x = s_x;
        y = s_y;
    }
    if (panel || rlp_pad_pointer(&x, &y) || rlp_live_pointer(&x, &y)) {
        data->state = LV_INDEV_STATE_PRESSED;
        data->point.x = x;
        data->point.y = y;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

static void init_lvgl(uint8_t rot, uint8_t bright, bool unsure, bool *lcd_ok, bool *touch_ok) {
    *lcd_ok   = (rlp_lcd_init(rot, bright, !unsure) == ESP_OK);
    *touch_ok = (rlp_touch_init() == ESP_OK);
    rlp_live_init();
    lv_init();
    /* One buffer is drawn while the other is sent. */
    const size_t px = (size_t)(unsure ? RLP_LCD_MAX_WIDTH : RLP_LCD_WIDTH) * LVGL_BUF_LINES;
    lv_color_t *a = heap_caps_malloc(px * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    lv_color_t *b = heap_caps_malloc(px * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!a || !b) abort();
    lv_disp_draw_buf_init(&s_draw_buf, a, b, px);

    lv_disp_drv_init(&s_disp_drv);
    s_disp_drv.hor_res = (lv_coord_t)rlp_lcd_width();
    s_disp_drv.ver_res = (lv_coord_t)rlp_lcd_height();
    s_disp_drv.flush_cb = lv_flush_cb;
    s_disp_drv.draw_buf = &s_draw_buf;
    lv_disp_drv_register(&s_disp_drv);

    lv_indev_drv_init(&s_indev_drv);
    s_indev_drv.type = LV_INDEV_TYPE_POINTER;
    s_indev_drv.read_cb = lv_touch_cb;
    lv_indev_drv_register(&s_indev_drv);
}

#define TRY_MS 6000

/* The panel has not said what it is. So all kinds are shown in turn until somebody says that one is right. */
static void choose_picture(void) {
    while (rlp_hw_boot_btn_pressed()) vTaskDelay(pdMS_TO_TICKS(20));
    for (unsigned n = 0; n < RLP_BOARD_TRIES * 3U; ++n) {
        rlp_board_try(n);
        rlp_lcd_restart_panel();
        s_disp_drv.hor_res = (lv_coord_t)rlp_lcd_width();
        s_disp_drv.ver_res = (lv_coord_t)rlp_lcd_height();
        lv_disp_drv_update(lv_disp_get_default(), &s_disp_drv);
        lv_obj_t *scr = lv_scr_act();
        lv_obj_clean(scr);
        lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
        lv_obj_t *l = lv_label_create(scr);
        lv_label_set_text_fmt(l, "Picture %u of %u\n\nWhite text on black, and not\nmirrored? Press BOOT%s.\n\n"
                              "If not, wait for the next one.", n % RLP_BOARD_TRIES + 1U, RLP_BOARD_TRIES,
                              g_board.touch != RLP_TOUCH_NONE ? "\nor touch the screen" : "");
        lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(l);
        lv_refr_now(NULL);
        for (int ms = 0; ms < TRY_MS; ms += 20) {
            if (rlp_hw_boot_btn_pressed() || rlp_touch_read(NULL, NULL)) {
                rlp_board_keep();
                rlp_lcd_apply_colors();
                rlp_log_event(RLP_LOG_INFO, "board", "Chosen: %s (%s)", g_board.id, rlp_board_parts());
                lv_obj_clean(scr);
                while (rlp_hw_boot_btn_pressed() || rlp_touch_read(NULL, NULL)) vTaskDelay(pdMS_TO_TICKS(20));
                return;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    /* Nobody there. The question comes again at the next start. */
    rlp_board_try(0);
    rlp_lcd_restart_panel();
    s_disp_drv.hor_res = (lv_coord_t)rlp_lcd_width();
    s_disp_drv.ver_res = (lv_coord_t)rlp_lcd_height();
    lv_disp_drv_update(lv_disp_get_default(), &s_disp_drv);
    lv_obj_clean(lv_scr_act());
}

void app_main(void) {
    rlp_vault_seed();
    rlp_log_init();
    rlp_crash_init();
    rlp_sys_set_state(RLP_SYS_BOOTING);
    rlp_log_event(RLP_LOG_INFO, "boot", "=== %s v%s (b%d, %s) ===", RLP_BRAND_NAME, RLP_FW_VERSION, RLP_FW_BUILD_NUM,
                  rlp_build_commit());
#ifdef RLP_DRILL_FAIL_GATE
    rlp_log_event(RLP_LOG_WARN, "boot", "DRILL BUILD [%s]: FAIL_GATE enabled (never release)",
                  k_rlp_drill_marker);
#endif
#ifdef RLP_DRILL_CRASH
    rlp_log_event(RLP_LOG_WARN, "boot", "DRILL BUILD [%s]: CRASH enabled (never release)",
                  k_rlp_drill_marker);
#endif

    rlp_flash_boost_start();

    rlp_sys_set_state(RLP_SYS_HW_INIT);
    rlp_hw_init();
    bool recovery_btn = rlp_hw_boot_btn_pressed();

    rlp_storage_init();
    rlp_pref_init();
    const bool unsure = rlp_board_settle();
    rlp_hw_reserve_pins();
    rlp_clock_apply_zone();
    rlp_sd_fw_init();
    rlp_http_stream_init();
    rlp_inst_init();
    rlp_dl_init();
    rlp_launcher_bkp_init();
    rlp_crypto_recover_key_files();

    rlp_sys_set_state(RLP_SYS_VALIDATING);
    rlp_space_init();
    esp_err_t upd_ok = rlp_update_init();
    const rlp_ota_status_t *ota = rlp_update_get_status();
    const rlp_hw_info_t    *hw  = rlp_hw_get_info();

    /* Load persistent boot state (only crash/WDT resets increment failure counter) */
    rlp_sys_boot_state_load(hw->reset_reason, ota->active_slot, ota->pending_verify);
    rlp_txn_load_and_recover(ota->pending_verify);

    rlp_crash_check();

    rlp_destruct_init();
    rlp_sys_set_state(RLP_SYS_CONFIG_LOAD);
    rlp_cfg_load();
    rlp_cfg_clean_old_backup();
    const rlp_config_t *cfg = rlp_cfg_get();

    bool lcd_ok = false, touch_ok = false;
    init_lvgl(cfg->rotation, cfg->brightness, unsure, &lcd_ok, &touch_ok);
    rlp_touch_set_transform(cfg->touch_cal, cfg->touch_invert_x != 0,
                            cfg->touch_invert_y != 0, cfg->touch_swap_xy != 0);
    if (unsure && lcd_ok) choose_picture();
    rlp_pad_init(touch_ok);

    const rlp_fw_meta_t *fw = rlp_update_get_meta();
    /* The eye is for a hard reset and for the first start. A return from an app goes straight on. */
    const bool eye = rlp_pref_get(RLP_PREF_START_EYE) != 0U &&
                     (ota->cold_start || rlp_pref_get(RLP_PREF_STARTED) == 0U);
    if (eye) {
        rlp_ui_boot_show(fw->version, g_board.id);
        rlp_ui_boot_update(25, "Validated partitions & boot state...");
        vTaskDelay(pdMS_TO_TICKS(150));
    }

    rlp_sys_set_state(RLP_SYS_DIAGNOSTICS);
    /* After the move to its home slot the launcher is checked again, but the update is already done. */
    if (ota->pending_verify && rlp_txn_get()->state == RLP_TXN_PENDING_VERIFY) {
        rlp_txn_update_state(RLP_TXN_HEALTH_CHECK, 0, NULL, NULL, NULL, NULL);
    }
    rlp_ui_boot_update(50, "Running boot health gate...");
    rlp_diag_run_checks(lcd_ok, touch_ok);
    const rlp_diag_report_t *rep = rlp_diag_get_report();

    /* Critical offline health gate — NEVER requires Wi-Fi, GitHub, or SNTP! */
    char gate_reason[48] = {0};
    bool gate_ok = (upd_ok == ESP_OK) && rlp_diag_boot_gate_ok(gate_reason, sizeof(gate_reason));

#ifdef RLP_DRILL_FAIL_GATE
    if (ota->pending_verify) {
        gate_ok = false;
        snprintf(gate_reason, sizeof(gate_reason), "Drill: forced gate fail");
    }
#endif

    if (ota->pending_verify && !gate_ok) {
        rlp_sys_boot_record_failure(gate_reason[0] ? gate_reason : "Health gate fail", RLP_BOOT_RES_HEALTH_FAIL);
        rlp_log_event(RLP_LOG_ERR, "boot", "PENDING_VERIFY health gate FAILED (%s) - rolling back!",
                      gate_reason[0] ? gate_reason : "critical");
        rlp_update_rollback_and_reboot();
    }

#ifdef RLP_DRILL_CRASH
    if (ota->pending_verify) {
        rlp_log_event(RLP_LOG_ERR, "boot", "DRILL BUILD: forcing abort() before mark_healthy");
        abort();
    }
#endif

    rlp_sys_set_state(RLP_SYS_APP_INIT);
    rlp_gh_init();
    rlp_web_init_pin();

    const rlp_boot_state_t *bs = rlp_sys_boot_state_get();
    recovery_btn = recovery_btn || rlp_hw_boot_btn_pressed(); /* Pressed since the start */
    rlp_boot_mode_t boot_mode = rlp_boot_choose_mode(
        recovery_btn, !gate_ok, bs->safe_mode_requested, bs->consecutive_fails);

    if (boot_mode == RLP_BOOT_MODE_RECOVERY) {
        rlp_sys_set_state(RLP_SYS_RECOVERY);
        const char *reason = recovery_btn ? "BOOT held at startup"
                           : rlp_storage_get_info()->nvs_damaged ? "The settings cannot be read"
                           : !gate_ok ? (gate_reason[0] ? gate_reason : "Critical health check failed")
                           : "Repeated crash/WDT resets (>=3)";
        rlp_log_event(RLP_LOG_WARN, "boot", "RECOVERY MODE: %s", reason);
        rlp_diag_save_snapshot();
        rlp_app_ui_show_recovery(reason);
    } else if (boot_mode == RLP_BOOT_MODE_SAFE_MODE) {
        /* Safe Mode: core diagnostics, config repair, rollback & reboot — NO Wi-Fi/Web/AutoCheck */
        rlp_sys_set_state(RLP_SYS_SAFE_MODE);
        rlp_log_event(RLP_LOG_WARN, "boot", "SAFE MODE active (network/services disabled)");
        rlp_diag_save_snapshot();
        rlp_app_ui_show_recovery("Safe mode: nonessential services off");
    } else {
        rlp_ui_boot_update(75, "Starting Wi-Fi & update services...");
        rlp_net_start_services(); /* With a locked vault: later, after the passphrase */
        rlp_gh_start_auto_checker();

        /* Health gate passed completely offline — mark image valid & record good boot */
        rlp_update_mark_healthy();
        rlp_sys_boot_record_healthy(fw->version);
        rlp_diag_save_snapshot();

        if (ota->home_layout && ota->running_in_ota1 && !ota->pending_verify) {
            /* Returns only when the move failed or is not allowed; ota_1 keeps running then. */
            rlp_update_move_home(rlp_app_ui_show_move_home);
        }

        rlp_ui_boot_update(100, "Press BOOT now for the start menu");
        const bool first = rlp_pref_get(RLP_PREF_STARTED) == 0U;
        const bool wants_menu = eye && rlp_ui_boot_finish();
        if (first) rlp_pref_set(RLP_PREF_STARTED, 1U);

        if (wants_menu) {
            /* Go on without calibration, it would need a finger first */
        } else if (touch_ok && !rlp_cfg_touch_cal_usable(rlp_cfg_get())) {
            rlp_touch_calibrate_and_save();
        } else if (touch_ok) {
            rlp_log_event(RLP_LOG_INFO, "touch", "Using saved touch calibration");
        }

        {
            rlp_sys_set_state(RLP_SYS_RUNNING);
            if (wants_menu) {
                rlp_pad_swallow();
                rlp_app_ui_show_start_menu();
            } else {
                rlp_app_ui_show_home();
                if (first) rlp_app_ui_show_setup();
            }
            rlp_pad_hint();
            rlp_log_event(RLP_LOG_INFO, "boot", "Home after %u ms", (unsigned)(esp_timer_get_time() / 1000));
            rlp_fm_clean_left();
            rlp_launcher_bkp_start_auto();
        }
    }

    rlp_log_event(RLP_LOG_INFO, "boot", "[RLP24] State=%s Heap=%luB OTA=%u%%",
                  rlp_sys_state_str(rlp_sys_get_state()),
                  (unsigned long)esp_get_free_heap_size(),
                  (unsigned)rep->ota_used_pct);
    printf("[RLP24] WebAdminPIN: see LCD (CONNECT/SETTINGS)\n");

    vTaskPrioritySet(NULL, RLP_UI_PRIO);
    while (true) {
        if (!ui_peer_viewing()) rlp_pad_poll();
        ui_peer_draw();
        lv_timer_handler();
        if (rlp_lcd_take_redraw()) lv_obj_invalidate(lv_scr_act());
        rlp_app_ui_tick();
        rlp_live_service();
        rlp_usbf_poll();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}
