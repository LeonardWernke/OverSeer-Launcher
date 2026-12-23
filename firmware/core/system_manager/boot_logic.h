#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RLP_BOOT_MIN_HEAP_BYTES 32768U

typedef enum {
    RLP_BOOT_RES_UNKNOWN = 0,
    RLP_BOOT_RES_OK,
    RLP_BOOT_RES_HEALTH_FAIL,
    RLP_BOOT_RES_CRASH_RESET,
    RLP_BOOT_RES_SAFE_MODE,
    RLP_BOOT_RES_RECOVERY,
} rlp_boot_result_t;

typedef enum {
    RLP_BOOT_MODE_NORMAL = 0,
    RLP_BOOT_MODE_SAFE_MODE,
    RLP_BOOT_MODE_RECOVERY,
} rlp_boot_mode_t;

typedef struct {
    bool     flash_ok;
    bool     partitions_ok;
    bool     fw_image_ok;
    bool     hw_compat_ok;
    bool     nvs_ok;
    uint32_t free_heap_bytes;
} rlp_boot_gate_input_t;

void rlp_boot_apply_load_outcome(
    uint32_t *consecutive_fails,
    uint8_t *last_boot_result,
    char *recovery_reason,
    size_t reason_len,
    bool is_crash_reset,
    bool pending_verify);

bool rlp_boot_should_enter_recovery(
    bool force_btn_held,
    bool diag_recovery_required,
    uint32_t consecutive_fails);

bool rlp_boot_should_enter_safe_mode(
    bool safe_mode_requested,
    uint32_t consecutive_fails);

rlp_boot_mode_t rlp_boot_choose_mode(
    bool force_btn_held,
    bool diag_recovery_required,
    bool safe_mode_requested,
    uint32_t consecutive_fails);

bool rlp_boot_gate_eval(
    const rlp_boot_gate_input_t *in,
    char *out_reason,
    size_t len);
