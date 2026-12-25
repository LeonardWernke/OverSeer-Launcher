#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "system_manager/boot_logic.h"

typedef enum {
    RLP_SYS_BOOTING = 0,
    RLP_SYS_VALIDATING,
    RLP_SYS_HW_INIT,
    RLP_SYS_DIAGNOSTICS,
    RLP_SYS_CONFIG_LOAD,
    RLP_SYS_APP_INIT,
    RLP_SYS_RUNNING,
    RLP_SYS_SAFE_MODE,
    RLP_SYS_RECOVERY,
    RLP_SYS_FAULT,
} rlp_sys_state_t;

typedef struct {
    uint32_t boot_count;
    uint32_t consecutive_fails;
    int      last_reset_reason;
    uint8_t  last_boot_result;
    char     current_slot[17];
    char     prev_slot[17];
    char     prev_good_version[32];
    char     recovery_reason[64];
    bool     pending_verify;
    bool     safe_mode_requested;
} rlp_boot_state_t;

void rlp_sys_set_state(rlp_sys_state_t state);
rlp_sys_state_t rlp_sys_get_state(void);
const char *rlp_sys_state_str(rlp_sys_state_t state);
const char *rlp_sys_boot_result_str(uint8_t res);

void rlp_sys_boot_state_load(int reset_reason, const char *cur_slot, bool pending_verify);
const rlp_boot_state_t *rlp_sys_boot_state_get(void);
void rlp_sys_boot_record_healthy(const char *fw_version);
void rlp_sys_boot_record_failure(const char *reason, uint8_t result_code);
void rlp_sys_request_safe_mode(const char *reason);

/* Legacy helpers mapped to structured boot-state manager */
uint32_t rlp_sys_boot_fail_count_inc(void);
void     rlp_sys_boot_fail_count_clear(void);
uint32_t rlp_sys_boot_fail_count_get(void);
bool     rlp_sys_should_enter_recovery(bool force_btn_held, bool diag_recovery_required);
bool     rlp_sys_should_enter_safe_mode(void);

bool rlp_sys_is_crash_reset(int reset_reason);
void rlp_sys_safe_restart(const char *reason);
esp_err_t rlp_sys_wipe_device(void);
/* Erases the whole SD card, makes a new file system and restarts. Also for a card that cannot be read.
 * ESP_ERR_INVALID_STATE: another job runs. After any other error the screen says what is wrong. */
esp_err_t rlp_sys_format_card(void);
/* Overwrites a file on the SD card, then deletes it. False: it is still there or was not overwritten. */
bool rlp_sys_shred_file(const char *path);
/* The same, and it also deletes /overseer, /firmware and /launcher on the SD card.
 * whole_card: everything on the card, also files that are not from OverSeer.
 * decoy: the screen shows an update being installed, not that the board is being erased.
 * disable: at the end the launcher goes too. The board does not start any more until it is flashed over USB. */
esp_err_t rlp_sys_self_destruct(bool decoy, bool whole_card, bool disable);
