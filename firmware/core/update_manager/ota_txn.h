#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "update_manager/ota_txn_logic.h"

void rlp_txn_load_and_recover(bool is_pending_verify);
const rlp_ota_txn_t *rlp_txn_get(void);

void rlp_txn_begin(const char *target_ver, const char *prev_ver,
                   const char *target_slot, const char *prev_slot, uint32_t expected_sz);
void rlp_txn_update_state(rlp_txn_state_t st, uint32_t bytes_written,
                          const char *sha_prefix, const char *key_id,
                          const char *sig_status, const char *err_msg);
void rlp_txn_commit_boot_ok(void);
void rlp_txn_mark_rolled_back(const char *reason);
