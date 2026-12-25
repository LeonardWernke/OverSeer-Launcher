#include "diagnostics_manager/diagnostics_manager.h"
#include "diagnostics_manager/crash_report.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "board.h"
#include "configuration_manager/configuration_manager.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hardware_manager/hardware_manager.h"
#include "logging_manager/logging_manager.h"
#include "network_manager/network_manager.h"
#include "rlp_brand.h"
#include "storage_manager/storage_manager.h"
#include "system_manager/boot_logic.h"
#include "system_manager/system_manager.h"
#include "update_manager/crypto_verify.h"
#include "update_manager/ota_txn.h"
#include "update_manager/update_manager.h"

static rlp_diag_report_t s_rep;

void rlp_diag_refresh_metrics(void) {
    s_rep.free_heap_bytes      = esp_get_free_heap_size();
    s_rep.min_heap_bytes       = esp_get_minimum_free_heap_size();
    s_rep.largest_block_bytes  = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_rep.main_stack_hwm_bytes = (uint32_t)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t));
    s_rep.uptime_s             = (uint32_t)(esp_timer_get_time() / 1000000ULL);
}

void rlp_diag_run_checks(bool display_ok, bool touch_ok) {
    memset(&s_rep, 0, sizeof(s_rep));
    const rlp_hw_info_t      *hw  = rlp_hw_get_info();
    const rlp_storage_info_t *st  = rlp_storage_get_info();
    const rlp_ota_status_t   *ota = rlp_update_get_status();

    s_rep.flash_ok        = (hw->flash_bytes >= RLP_FLASH_EXPECTED_BYTES);
    s_rep.partitions_ok   = ota->partition_table_ok;
    s_rep.fw_image_ok     = ota->running_img_valid;
    s_rep.hw_compat_ok    = rlp_hw_is_compatible(RLP_HW_COMPAT_ID, NULL, 0);
    s_rep.nvs_ok          = st->nvs_ok;
    s_rep.spiffs_ok       = st->spiffs_ok;
    s_rep.sd_fitted       = st->sd_ok;
    s_rep.cfg_ok          = rlp_cfg_loaded_cleanly();
    s_rep.display_ok      = display_ok;
    s_rep.touch_ok        = touch_ok;
    s_rep.ota_used_pct    = ota->active_used_pct;
    s_rep.ota_budget_warn = (ota->active_used_pct >= ota->active_warn_pct);

    rlp_diag_refresh_metrics();

    char reason[48] = {0};
    s_rep.boot_gate_passed = rlp_diag_boot_gate_ok(reason, sizeof(reason));

    if (!s_rep.boot_gate_passed) {
        s_rep.overall = RLP_HEALTH_RECOVERY_REQUIRED;
    } else if (!s_rep.spiffs_ok || !s_rep.display_ok || st->spiffs_low_warn ||
               s_rep.ota_budget_warn || s_rep.free_heap_bytes < 65536) {
        s_rep.overall = RLP_HEALTH_DEGRADED;
    } else {
        s_rep.overall = RLP_HEALTH_HEALTHY;
    }

    rlp_log_event(s_rep.overall == RLP_HEALTH_HEALTHY ? RLP_LOG_INFO : RLP_LOG_WARN,
                  "diag", "Health=%s Gate=%s Heap=%luK Min=%luK OTA=%u%% LCD=%d Touch=%d",
                  rlp_diag_health_str(s_rep.overall),
                  s_rep.boot_gate_passed ? "PASS" : reason,
                  (unsigned long)(s_rep.free_heap_bytes / 1024),
                  (unsigned long)(s_rep.min_heap_bytes / 1024),
                  (unsigned)s_rep.ota_used_pct,
                  s_rep.display_ok, s_rep.touch_ok);
}

/* Critical checks ONLY — network/SD/GitHub/SNTP/touch never cause rollback! */
bool rlp_diag_boot_gate_ok(char *out_reason, size_t len) {
    const rlp_boot_gate_input_t in = {
        .flash_ok        = s_rep.flash_ok,
        .partitions_ok   = s_rep.partitions_ok,
        .fw_image_ok     = s_rep.fw_image_ok,
        .hw_compat_ok    = s_rep.hw_compat_ok,
        .nvs_ok          = s_rep.nvs_ok,
        .free_heap_bytes = s_rep.free_heap_bytes,
    };
    return rlp_boot_gate_eval(&in, out_reason, len);
}

size_t rlp_diag_export_text(char *out, size_t out_len) {
    if (!out || out_len < 64) return 0;
    rlp_diag_refresh_metrics();
    const rlp_boot_state_t   *bs  = rlp_sys_boot_state_get();
    const rlp_hw_info_t      *hw  = rlp_hw_get_info();
    const rlp_fw_meta_t      *fw  = rlp_update_get_meta();
    const rlp_ota_status_t   *ota = rlp_update_get_status();
    const rlp_storage_info_t *st  = rlp_storage_get_info();
    const rlp_ota_txn_t      *tx  = rlp_txn_get();
    rlp_net_status_t ns; rlp_net_get_status(&ns);
    rlp_key_info_t ki; rlp_crypto_get_key_info(&ki);

    int n = snprintf(out, out_len,
        "=== " RLP_BRAND_UPPER " DIAGNOSTIC REPORT ===\n"
        "[BOOT]\n"
        "  Reason: %s  Count: %lu  Fails: %lu  Result: %s\n"
        "  Slot: %s  PrevSlot: %s  PrevGood: %s\n"
        "  FW: v%s (b%lu) [%s]  State: %s  Gate: %s\n"
        "[HARDWARE]\n"
        "  Board: %s  Chip: %s rev%u.%u @%luMHz  Flash: %luMB\n"
        "  Heap: %luB  Min: %luB  MaxBlk: %luB  Up: %lus\n"
        "[STORAGE]\n"
        "  NVS: %s  SPIFFS: %lu/%luKB (%luKB free%s)  SD: %s\n"
        "  OTA: %u%% (%lu/%luB%s)  Alt: %s (%s)\n"
        "[SECURITY]\n"
        "  PubKey: %s  KeyID: %s  Revoked: %s  PendingKey: %s\n"
        "  SecureBoot: OFF(deferred)  FlashEnc: OFF(deferred)\n"
        "[NETWORK]\n"
        "  WiFi: %s  RSSI: %d  SNTP: %s\n"
        "[RECOVERY / TXN]\n"
        "  RecReason: %s\n"
        "  LastTxn: %s target=%s sig=%s err=%s\n",
        rlp_hw_reset_reason_str(hw->reset_reason), (unsigned long)bs->boot_count,
        (unsigned long)bs->consecutive_fails, rlp_sys_boot_result_str(bs->last_boot_result),
        ota->active_slot, bs->prev_slot[0] ? bs->prev_slot : "-",
        bs->prev_good_version[0] ? bs->prev_good_version : "-",
        fw->version, (unsigned long)fw->build_number, fw->channel,
        rlp_sys_state_str(rlp_sys_get_state()), s_rep.boot_gate_passed ? "PASS" : "FAIL",
        g_board.id, hw->chip_model, hw->chip_revision / 100, hw->chip_revision % 100,
        (unsigned long)hw->cpu_mhz, (unsigned long)(hw->flash_bytes / (1024 * 1024)),
        (unsigned long)s_rep.free_heap_bytes, (unsigned long)s_rep.min_heap_bytes,
        (unsigned long)s_rep.largest_block_bytes, (unsigned long)s_rep.uptime_s,
        st->nvs_ok ? "OK" : "FAIL", (unsigned long)st->spiffs_used_kb,
        (unsigned long)st->spiffs_total_kb, (unsigned long)st->spiffs_free_kb,
        st->spiffs_low_warn ? " LOW!" : "", st->sd_ok ? "OK" : "NO",
        (unsigned)ota->active_used_pct, (unsigned long)ota->active_used_bytes,
        (unsigned long)ota->active_size_bytes, s_rep.ota_budget_warn ? " WARN" : "",
        ota->alt_slot, ota->alt_img_valid ? ota->alt_version : "empty",
        ki.provisioned ? "YES" : "NO", ki.key_id[0] ? ki.key_id : "-",
        ki.revoked ? "YES" : "NO", ki.pending_approval ? ki.pending_fp : "NO",
        ns.connected ? "Connected" : "Offline", ns.rssi,
        (time(NULL) > 1700000000) ? "SYNCED" : "UNSYNCED",
        bs->recovery_reason[0] ? bs->recovery_reason : "none",
        rlp_txn_state_str(tx->state), tx->target_version[0] ? tx->target_version : "-",
        tx->sig_status[0] ? tx->sig_status : "-", tx->error_msg[0] ? tx->error_msg : "none");
    size_t len = (n > 0) ? ((size_t)n < out_len ? (size_t)n : out_len - 1) : 0;
    if (rlp_crash_has() && len + 64U < out_len) {
        len += (size_t)snprintf(out + len, out_len - len, "[LAST CRASH]\n");
        len += rlp_crash_read(out + len, out_len - len);
    }
    return len;
}

void rlp_diag_save_snapshot(void) {
    char *buf = (char *)malloc(2048);
    if (!buf) return;
    size_t n = rlp_diag_export_text(buf, 2048);
    if (n > 0) {
        FILE *f = fopen("/storage/diag_last.txt", "wb");
        if (f) {
            fwrite(buf, 1, n, f);
            fclose(f);
        }
    }
    free(buf);
}

void rlp_diag_clear_traces(void) {
    static const char *const kFiles[] = {
        "/storage/diag_last.txt", "/storage/boot.log", "/storage/update_hist.log",
    };
    rlp_log_enable_file(false);
    for (size_t i = 0; i < sizeof(kFiles) / sizeof(kFiles[0]); ++i) remove(kFiles[i]);
    rlp_crash_clear();
    rlp_log_clear_ram();
    rlp_log_enable_file(true);
}

const rlp_diag_report_t *rlp_diag_get_report(void) { return &s_rep; }

const char *rlp_diag_health_str(rlp_health_state_t state) {
    switch (state) {
        case RLP_HEALTH_HEALTHY:           return "HEALTHY";
        case RLP_HEALTH_DEGRADED:          return "DEGRADED";
        case RLP_HEALTH_RECOVERY_REQUIRED: return "RECOVERY";
        default:                           return "UNKNOWN";
    }
}
