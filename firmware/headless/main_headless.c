/* The start of a board without a screen. The order is the one of main/main.c, which has the reasons. */
#include <stdio.h>
#include "app_manager/app_download.h"
#include "app_manager/app_install.h"
#include "app_manager/app_prefs.h"
#include "app_manager/app_space.h"
#include "app_manager/app_updates.h"
#include "app_manager/sd_files.h"
#include "app_ui.h"
#include "board.h"
#include "configuration_manager/configuration_manager.h"
#include "diagnostics_manager/crash_report.h"
#include "diagnostics_manager/diagnostics_manager.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "github_manager/github_manager.h"
#include "hardware_manager/hardware_manager.h"
#include "headless.h"
#include "logging_manager/logging_manager.h"
#include "network_manager/http_stream.h"
#include "network_manager/network_manager.h"
#include "rlp_brand.h"
#include "rlp_version.h"
#include "storage_manager/launcher_backup.h"
#include "storage_manager/sd_firmware.h"
#include "storage_manager/storage_manager.h"
#include "system_manager/boot_logic.h"
#include "system_manager/clock.h"
#include "system_manager/destruct.h"
#include "system_manager/flash_boost.h"
#include "system_manager/services.h"
#include "system_manager/system_manager.h"
#include "update_manager/crypto_verify.h"
#include "update_manager/ota_txn.h"
#include "update_manager/update_manager.h"
#include "vault/vault_board.h"
#include "web_ui/web_server.h"

#define MAIN_PRIO        6
#define HOLD_MS          3000U   /* BOOT: hotspot on or off */
#define TRY_AGAIN_MS     300000U /* Nobody sees a board in Recovery, so it tries again by itself */

static uint8_t s_countdown; /* Seconds until the app starts, 0: no countdown */

void rlp_headless_stop_countdown(void) {
    if (s_countdown == 0U) return;
    s_countdown = 0;
    rlp_log_event(RLP_LOG_INFO, "app", "The app does not start by itself this time");
}

const char *rlp_headless_start_app(void) {
    if (rlp_inst_is_busy() || rlp_launcher_bkp_is_restoring()) return "Wait for current job";
    rlp_launcher_bkp_cancel();
    rlp_launcher_bkp_wait_idle(1000U);
    const rlp_ota_status_t *ota = rlp_update_get_status();
    if (ota->home_layout && ota->running_in_ota1) return "Update not finished";
    const esp_err_t err = rlp_update_start_other_slot();
    return err == ESP_OK                  ? NULL
           : err == ESP_ERR_NOT_SUPPORTED ? "Needs USB bootloader update"
           : err == ESP_ERR_INVALID_STATE ? "Busy: job running"
                                          : "Could not start app";
}

static void start_countdown(void) {
    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    char name[RLP_INST_NAME_MAX + 1U];
    const uint32_t s = rlp_pref_get(RLP_PREF_AUTOSTART);
    /* An armed dead man's switch needs the launcher to run until the clock is set. */
    if (s == 0U || dst.grace || dst.locked || (dst.days > 0U && !dst.clock_set) ||
        !rlp_update_get_status()->cold_start || !rlp_inst_app_name(name, sizeof(name))) return;
    s_countdown = s > 60U ? 60U : (uint8_t)s;
    rlp_log_event(RLP_LOG_INFO, "app", "%.40s starts in %u s. Any command stops that", name, (unsigned)s_countdown);
}

static void boot_button(uint32_t now) {
    static uint32_t s_since;
    static bool s_held, s_done;
    if (!rlp_hw_boot_btn_pressed()) {
        s_held = s_done = false;
        return;
    }
    if (!s_held) {
        s_held = true;
        s_since = now;
        rlp_headless_stop_countdown();
    }
    if (s_done || now - s_since < HOLD_MS) return;
    s_done = true;
    const bool on = rlp_pref_get(RLP_PREF_HOTSPOT) == 0U;
    rlp_config_t *cfg = rlp_cfg_get();
    if (on && cfg->web_ui_enabled == 0U) {
        cfg->web_ui_enabled = 1;
        rlp_cfg_save();
    }
    rlp_pref_set(RLP_PREF_HOTSPOT, on ? 1U : 0U);
    rlp_log_event(RLP_LOG_INFO, "net", "BOOT held: hotspot %s", on ? "on" : "off");
}

static void vault_tick(void) {
    rlp_vault_result_t r;
    static uint32_t s_used_at;
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000), limit = rlp_pref_get(RLP_PREF_VAULT_IDLE) * 60000U;
    const bool busy = rlp_inst_is_busy() || rlp_dl_busy() || rlp_launcher_bkp_is_busy() || rlp_vault_job_busy();
    if (busy || !rlp_vault_on() || rlp_vault_locked()) {
        s_used_at = now;
    } else if (limit > 0U && now - s_used_at > limit && rlp_web_idle_ms() > limit) {
        s_used_at = now;
        if (rlp_update_claim_op(RLP_FLASH_OP_SWITCH)) rlp_sys_safe_restart("vault locked");
    }
    if (!rlp_vault_job_take(&r)) return;
    if (r.err != ESP_OK) {
        printf("@no %s\n", rlp_vault_wait_s() > 0U ? "Wrong. Wait before you try again" : "Wrong passphrase, or another job runs");
        return;
    }
    rlp_cfg_vault_opened();
    rlp_web_vault_opened();
    rlp_destruct_check_in_known();
    if (rlp_sys_get_state() == RLP_SYS_RUNNING) rlp_net_start_services();
    printf("@ok Vault is open\n");
}

static void every_half_second(void) {
    if (rlp_destruct_poll()) {
        rlp_destruct_status_t d;
        rlp_destruct_get(&d);
        rlp_sys_self_destruct(d.decoy, d.card, d.disable);
        return;
    }
    static uint8_t s_half;
    if (s_countdown > 0U && (++s_half & 1U) == 0U && --s_countdown == 0U) {
        const char *why = rlp_headless_start_app();
        if (why) rlp_log_event(RLP_LOG_WARN, "app", "%s", why);
    }
    vault_tick();
    rlp_services_tick();
    rlp_upd_tick(s_countdown == 0U && !rlp_inst_is_busy() && !rlp_launcher_bkp_is_restoring() &&
                 rlp_update_get_active_op() == RLP_FLASH_OP_NONE);
    rlp_upd_take_event();
}

void app_main(void) {
    rlp_vault_seed();
    rlp_log_init();
    rlp_crash_init();
    rlp_sys_set_state(RLP_SYS_BOOTING);
    rlp_log_event(RLP_LOG_INFO, "boot", "=== %s v%s (b%d, %s), no screen ===", RLP_BRAND_NAME, RLP_FW_VERSION,
                  RLP_FW_BUILD_NUM, rlp_build_commit());
    rlp_flash_boost_start();

    rlp_sys_set_state(RLP_SYS_HW_INIT);
    rlp_hw_init();
    bool recovery_btn = rlp_hw_boot_btn_pressed();
    rlp_storage_init();
    rlp_pref_init();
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
    const esp_err_t upd_ok = rlp_update_init();
    const rlp_ota_status_t *ota = rlp_update_get_status();
    rlp_sys_boot_state_load(rlp_hw_get_info()->reset_reason, ota->active_slot, ota->pending_verify);
    rlp_txn_load_and_recover(ota->pending_verify);
    rlp_crash_check();
    rlp_destruct_init();
    rlp_sys_set_state(RLP_SYS_CONFIG_LOAD);
    rlp_cfg_load();
    rlp_cfg_clean_old_backup();

    rlp_sys_set_state(RLP_SYS_DIAGNOSTICS);
    if (ota->pending_verify && rlp_txn_get()->state == RLP_TXN_PENDING_VERIFY) {
        rlp_txn_update_state(RLP_TXN_HEALTH_CHECK, 0, NULL, NULL, NULL, NULL);
    }
    rlp_diag_run_checks(true, true); /* Nothing is missing */
    char gate_reason[48] = {0};
    const bool gate_ok = upd_ok == ESP_OK && rlp_diag_boot_gate_ok(gate_reason, sizeof(gate_reason));
    if (ota->pending_verify && !gate_ok) {
        rlp_sys_boot_record_failure(gate_reason[0] ? gate_reason : "Health gate fail", RLP_BOOT_RES_HEALTH_FAIL);
        rlp_log_event(RLP_LOG_ERR, "boot", "PENDING_VERIFY health gate FAILED (%s) - rolling back!",
                      gate_reason[0] ? gate_reason : "critical");
        rlp_update_rollback_and_reboot();
    }

    rlp_sys_set_state(RLP_SYS_APP_INIT);
    rlp_gh_init();
    rlp_web_init_pin();
    rlp_console_init();

    const rlp_boot_state_t *bs = rlp_sys_boot_state_get();
    recovery_btn = recovery_btn || rlp_hw_boot_btn_pressed();
    const rlp_boot_mode_t mode = rlp_boot_choose_mode(recovery_btn, !gate_ok, bs->safe_mode_requested, bs->consecutive_fails);
    if (mode == RLP_BOOT_MODE_RECOVERY || mode == RLP_BOOT_MODE_SAFE_MODE) {
        const bool safe = mode == RLP_BOOT_MODE_SAFE_MODE;
        rlp_sys_set_state(safe ? RLP_SYS_SAFE_MODE : RLP_SYS_RECOVERY);
        rlp_log_event(RLP_LOG_WARN, "boot", "%s: %s", safe ? "SAFE MODE" : "RECOVERY MODE",
                      safe ? "network off" : recovery_btn ? "BOOT held at startup"
                      : rlp_storage_get_info()->nvs_damaged ? "The settings cannot be read"
                      : gate_reason[0] ? gate_reason : "It crashed again and again");
        rlp_diag_save_snapshot();
    } else {
        rlp_net_start_services(); /* With a locked vault: later, after the passphrase */
        rlp_gh_start_auto_checker();
        rlp_update_mark_healthy();
        rlp_sys_boot_record_healthy(rlp_update_get_meta()->version);
        rlp_diag_save_snapshot();
        if (ota->home_layout && ota->running_in_ota1 && !ota->pending_verify) {
            rlp_update_move_home(rlp_app_ui_show_move_home);
        }
        if (rlp_pref_get(RLP_PREF_STARTED) == 0U) rlp_pref_set(RLP_PREF_STARTED, 1U);
        rlp_sys_set_state(RLP_SYS_RUNNING);
        rlp_fm_clean_left();
        rlp_launcher_bkp_start_auto();
        start_countdown();
    }
    rlp_log_event(RLP_LOG_INFO, "boot", "[RLP24] State=%s Heap=%luB OTA=%u%%", rlp_sys_state_str(rlp_sys_get_state()),
                  (unsigned long)esp_get_free_heap_size(), (unsigned)rlp_diag_get_report()->ota_used_pct);
    printf("@ready Type help\n");

    vTaskPrioritySet(NULL, MAIN_PRIO);
    uint32_t last = 0, used = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(10));
        const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        if (rlp_vault_leaving()) {
            rlp_vault_ui_clean();
            continue;
        }
        if (rlp_console_poll()) {
            used = now;
            rlp_headless_stop_countdown();
        }
        if (rlp_sys_get_state() == RLP_SYS_RUNNING) boot_button(now);
        if (rlp_headless_halted() || now - last < 500U) continue;
        last = now;
        if (rlp_sys_get_state() == RLP_SYS_RUNNING) {
            every_half_second();
        } else {
            vault_tick();
            if (now - used > TRY_AGAIN_MS && !rlp_storage_get_info()->nvs_damaged) rlp_sys_safe_restart("trying again");
        }
    }
}
