#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    RLP_HEALTH_HEALTHY = 0,
    RLP_HEALTH_DEGRADED,
    RLP_HEALTH_RECOVERY_REQUIRED,
} rlp_health_state_t;

typedef struct {
    bool               flash_ok;
    bool               partitions_ok;
    bool               fw_image_ok;
    bool               hw_compat_ok;
    bool               nvs_ok;
    bool               spiffs_ok;
    bool               sd_fitted;
    bool               cfg_ok;
    bool               display_ok;
    bool               touch_ok;
    uint32_t           free_heap_bytes;
    uint32_t           min_heap_bytes;
    uint32_t           largest_block_bytes;
    uint32_t           main_stack_hwm_bytes;
    uint32_t           uptime_s;
    uint8_t            ota_used_pct;
    bool               ota_budget_warn;
    bool               boot_gate_passed;
    rlp_health_state_t overall;
} rlp_diag_report_t;

void rlp_diag_run_checks(bool display_ok, bool touch_ok);
/* Structured health gate for PENDING_VERIFY firmware — NEVER requires Wi-Fi/GitHub/SNTP! */
bool rlp_diag_boot_gate_ok(char *out_reason, size_t len);
void rlp_diag_refresh_metrics(void);
size_t rlp_diag_export_text(char *out, size_t out_len);
void rlp_diag_save_snapshot(void);
/* Deletes the logs, the update history and the last report. */
void rlp_diag_clear_traces(void);
const rlp_diag_report_t *rlp_diag_get_report(void);
const char *rlp_diag_health_str(rlp_health_state_t state);
