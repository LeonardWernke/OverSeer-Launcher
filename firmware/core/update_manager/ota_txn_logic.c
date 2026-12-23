#include "update_manager/ota_txn_logic.h"

#include <stddef.h>
#include <stdio.h>
#include "configuration_manager/config_logic.h"

const char *rlp_txn_state_str(uint8_t st) {
    switch ((rlp_txn_state_t)st) {
        case RLP_TXN_IDLE:               return "IDLE";
        case RLP_TXN_REQUESTED:          return "REQUESTED";
        case RLP_TXN_DOWNLOADING:        return "DOWNLOADING";
        case RLP_TXN_DOWNLOADED:         return "DOWNLOADED";
        case RLP_TXN_HASH_VERIFIED:      return "HASH_VERIFIED";
        case RLP_TXN_SIGNATURE_VERIFIED: return "SIGNATURE_VERIFIED";
        case RLP_TXN_READY_TO_INSTALL:   return "READY_TO_INSTALL";
        case RLP_TXN_INSTALLING:         return "INSTALLING";
        case RLP_TXN_PENDING_VERIFY:     return "PENDING_VERIFY";
        case RLP_TXN_HEALTH_CHECK:       return "HEALTH_CHECK";
        case RLP_TXN_COMMITTED:          return "COMMITTED";
        case RLP_TXN_ABORTED:            return "ABORTED";
        case RLP_TXN_ROLLED_BACK:        return "ROLLED_BACK";
        default:                         return "UNKNOWN";
    }
}

void rlp_txn_seal(rlp_ota_txn_t *txn) {
    if (!txn) return;
    txn->magic = RLP_TXN_MAGIC;
    txn->crc32 = 0;
    txn->crc32 = rlp_crc32_compute(txn, offsetof(rlp_ota_txn_t, crc32));
}

bool rlp_txn_validate(const rlp_ota_txn_t *txn) {
    if (!txn || txn->magic != RLP_TXN_MAGIC) return false;
    if (txn->state > RLP_TXN_ROLLED_BACK) return false;
    return rlp_crc32_compute(txn, offsetof(rlp_ota_txn_t, crc32)) == txn->crc32;
}

bool rlp_txn_transition_allowed(uint8_t from_state, uint8_t to_state) {
    if (to_state == RLP_TXN_ABORTED) {
        return (from_state >= RLP_TXN_REQUESTED && from_state <= RLP_TXN_INSTALLING);
    }
    if (to_state == RLP_TXN_ROLLED_BACK) {
        return (from_state == RLP_TXN_PENDING_VERIFY || from_state == RLP_TXN_HEALTH_CHECK);
    }
    switch ((rlp_txn_state_t)from_state) {
        case RLP_TXN_IDLE:
        case RLP_TXN_COMMITTED:
        case RLP_TXN_ABORTED:
        case RLP_TXN_ROLLED_BACK:        return (to_state == RLP_TXN_REQUESTED);
        case RLP_TXN_REQUESTED:          return (to_state == RLP_TXN_DOWNLOADING);
        case RLP_TXN_DOWNLOADING:        return (to_state == RLP_TXN_DOWNLOADED);
        case RLP_TXN_DOWNLOADED:         return (to_state == RLP_TXN_HASH_VERIFIED);
        case RLP_TXN_HASH_VERIFIED:      return (to_state == RLP_TXN_SIGNATURE_VERIFIED ||
                                                 to_state == RLP_TXN_READY_TO_INSTALL); /* No key, user agreed */
        case RLP_TXN_SIGNATURE_VERIFIED: return (to_state == RLP_TXN_READY_TO_INSTALL);
        case RLP_TXN_READY_TO_INSTALL:   return (to_state == RLP_TXN_INSTALLING);
        case RLP_TXN_INSTALLING:         return (to_state == RLP_TXN_PENDING_VERIFY);
        case RLP_TXN_PENDING_VERIFY:     return (to_state == RLP_TXN_HEALTH_CHECK);
        case RLP_TXN_HEALTH_CHECK:       return (to_state == RLP_TXN_COMMITTED);
        default:                         return false;
    }
}

bool rlp_txn_recover(rlp_ota_txn_t *txn, bool is_pending_verify) {
    if (!txn) return false;
    if (txn->state == RLP_TXN_INSTALLING && is_pending_verify) {
        txn->state = RLP_TXN_PENDING_VERIFY;
        rlp_txn_seal(txn);
        return true;
    }
    if (txn->state >= RLP_TXN_REQUESTED && txn->state <= RLP_TXN_INSTALLING) {
        txn->state = RLP_TXN_ABORTED;
        snprintf(txn->error_msg, sizeof(txn->error_msg), "Interrupted by reset/power loss");
        rlp_txn_seal(txn);
        return true;
    }
    if ((txn->state == RLP_TXN_PENDING_VERIFY || txn->state == RLP_TXN_HEALTH_CHECK) &&
        !is_pending_verify) {
        txn->state = RLP_TXN_ROLLED_BACK;
        snprintf(txn->error_msg, sizeof(txn->error_msg), "Bootloader rolled back image");
        rlp_txn_seal(txn);
        return true;
    }
    return false;
}
