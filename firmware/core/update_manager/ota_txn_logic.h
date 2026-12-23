#pragma once
#include <stdbool.h>
#include <stdint.h>

#define RLP_TXN_MAGIC 0x5254584EU /* "RTXN" */

typedef enum {
    RLP_TXN_IDLE = 0,
    RLP_TXN_REQUESTED,
    RLP_TXN_DOWNLOADING,
    RLP_TXN_DOWNLOADED,
    RLP_TXN_HASH_VERIFIED,
    RLP_TXN_SIGNATURE_VERIFIED,
    RLP_TXN_READY_TO_INSTALL,
    RLP_TXN_INSTALLING,
    RLP_TXN_PENDING_VERIFY,
    RLP_TXN_HEALTH_CHECK,
    RLP_TXN_COMMITTED,
    RLP_TXN_ABORTED,
    RLP_TXN_ROLLED_BACK,
} rlp_txn_state_t;

typedef struct {
    uint32_t magic;
    uint8_t  state;
    char     target_version[32];
    char     prev_version[32];
    char     target_slot[17];
    char     prev_slot[17];
    uint32_t expected_size;
    uint32_t bytes_written;
    char     sha256_prefix[17];
    char     key_id[17];
    char     sig_status[24];
    char     error_msg[48];
    uint32_t crc32;
} rlp_ota_txn_t;

const char *rlp_txn_state_str(uint8_t st);
void        rlp_txn_seal(rlp_ota_txn_t *txn);
bool        rlp_txn_validate(const rlp_ota_txn_t *txn);
bool        rlp_txn_transition_allowed(uint8_t from_state, uint8_t to_state);
bool        rlp_txn_recover(rlp_ota_txn_t *txn, bool is_pending_verify);
