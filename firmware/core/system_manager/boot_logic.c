#include "system_manager/boot_logic.h"

#include <stdio.h>
#include "rlp_version.h"

void rlp_boot_apply_load_outcome(
    uint32_t *consecutive_fails,
    uint8_t *last_boot_result,
    char *recovery_reason,
    size_t reason_len,
    bool is_crash_reset,
    bool pending_verify) {
    if (!consecutive_fails || !last_boot_result) return;

    /* Only increment consecutive_fails for actual crash/WDT resets or pending-verify instability.
     * Ordinary power-ons and intentional SW restarts do NOT falsely trigger recovery! */
    if (is_crash_reset) {
        (*consecutive_fails)++;
        *last_boot_result = (uint8_t)RLP_BOOT_RES_CRASH_RESET;
        if (recovery_reason && reason_len > 0) {
            snprintf(recovery_reason, reason_len,
                     "Crash/WDT reset loop (%lu)", (unsigned long)*consecutive_fails);
        }
    } else if (pending_verify && *last_boot_result == (uint8_t)RLP_BOOT_RES_UNKNOWN) {
        (*consecutive_fails)++;
    }
}

bool rlp_boot_should_enter_recovery(
    bool force_btn_held,
    bool diag_recovery_required,
    uint32_t consecutive_fails) {
    return force_btn_held || diag_recovery_required || (consecutive_fails >= RLP_MAX_BOOT_FAILURES);
}

bool rlp_boot_should_enter_safe_mode(
    bool safe_mode_requested,
    uint32_t consecutive_fails) {
    return safe_mode_requested || (consecutive_fails == 2);
}

rlp_boot_mode_t rlp_boot_choose_mode(
    bool force_btn_held,
    bool diag_recovery_required,
    bool safe_mode_requested,
    uint32_t consecutive_fails) {
    if (rlp_boot_should_enter_recovery(force_btn_held, diag_recovery_required, consecutive_fails)) {
        return RLP_BOOT_MODE_RECOVERY;
    }
    if (rlp_boot_should_enter_safe_mode(safe_mode_requested, consecutive_fails)) {
        return RLP_BOOT_MODE_SAFE_MODE;
    }
    return RLP_BOOT_MODE_NORMAL;
}

/* Critical checks ONLY — network/SD/GitHub/SNTP/touch never cause rollback! */
bool rlp_boot_gate_eval(
    const rlp_boot_gate_input_t *in,
    char *out_reason,
    size_t len) {
    if (!in) {
        if (out_reason && len > 0) snprintf(out_reason, len, "Missing gate input");
        return false;
    }
    if (!in->flash_ok)      { if (out_reason && len > 0) snprintf(out_reason, len, "Flash too small"); return false; }
    if (!in->partitions_ok) { if (out_reason && len > 0) snprintf(out_reason, len, "Partition table invalid"); return false; }
    if (!in->fw_image_ok)   { if (out_reason && len > 0) snprintf(out_reason, len, "App image invalid"); return false; }
    if (!in->hw_compat_ok)  { if (out_reason && len > 0) snprintf(out_reason, len, "HW compat mismatch"); return false; }
    if (!in->nvs_ok)        { if (out_reason && len > 0) snprintf(out_reason, len, "NVS init failed"); return false; }
    if (in->free_heap_bytes < RLP_BOOT_MIN_HEAP_BYTES) {
        if (out_reason && len > 0) snprintf(out_reason, len, "Critical low heap");
        return false;
    }
    return true;
}
