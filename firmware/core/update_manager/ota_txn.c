#include "update_manager/ota_txn.h"

#include <stdio.h>
#include <string.h>
#include "logging_manager/logging_manager.h"
#include "nvs.h"

#define RLP_TXN_NVS_NS  "rlp_txn"
#define RLP_TXN_NVS_KEY "txn"

static rlp_ota_txn_t s_txn;

static void txn_save(void) {
    rlp_txn_seal(&s_txn);
    nvs_handle_t h = 0;
    if (nvs_open(RLP_TXN_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, RLP_TXN_NVS_KEY, &s_txn, sizeof(s_txn));
        nvs_commit(h);
        nvs_close(h);
    }
}

void rlp_txn_load_and_recover(bool is_pending_verify) {
    memset(&s_txn, 0, sizeof(s_txn));
    s_txn.magic = RLP_TXN_MAGIC;
    s_txn.state = RLP_TXN_IDLE;

    nvs_handle_t h = 0;
    if (nvs_open(RLP_TXN_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        rlp_ota_txn_t loaded;
        size_t sz = sizeof(loaded);
        if (nvs_get_blob(h, RLP_TXN_NVS_KEY, &loaded, &sz) == ESP_OK &&
            rlp_txn_validate(&loaded)) {
            s_txn = loaded;
        }
        nvs_close(h);
    }

    uint8_t before = s_txn.state;
    if (rlp_txn_recover(&s_txn, is_pending_verify)) {
        txn_save();
        rlp_log_event(RLP_LOG_WARN, "txn", "Recovered OTA txn: %s -> %s (%s)",
                      rlp_txn_state_str(before), rlp_txn_state_str(s_txn.state), s_txn.error_msg);
    } else if (s_txn.state != RLP_TXN_IDLE) {
        rlp_log_event(RLP_LOG_INFO, "txn", "Last OTA txn: %s target=%s",
                      rlp_txn_state_str(s_txn.state), s_txn.target_version);
    }
}

const rlp_ota_txn_t *rlp_txn_get(void) { return &s_txn; }

void rlp_txn_begin(const char *target_ver, const char *prev_ver,
                   const char *target_slot, const char *prev_slot, uint32_t expected_sz) {
    memset(&s_txn, 0, sizeof(s_txn));
    s_txn.state = RLP_TXN_REQUESTED;
    snprintf(s_txn.target_version, sizeof(s_txn.target_version), "%s", target_ver ? target_ver : "");
    snprintf(s_txn.prev_version, sizeof(s_txn.prev_version), "%s", prev_ver ? prev_ver : "");
    snprintf(s_txn.target_slot, sizeof(s_txn.target_slot), "%s", target_slot ? target_slot : "");
    snprintf(s_txn.prev_slot, sizeof(s_txn.prev_slot), "%s", prev_slot ? prev_slot : "");
    s_txn.expected_size = expected_sz;
    txn_save();
}

void rlp_txn_update_state(rlp_txn_state_t st, uint32_t bytes_written,
                          const char *sha_prefix, const char *key_id,
                          const char *sig_status, const char *err_msg) {
    if (!rlp_txn_transition_allowed(s_txn.state, (uint8_t)st)) {
        rlp_log_event(RLP_LOG_WARN, "txn", "Unexpected txn transition %s -> %s",
                      rlp_txn_state_str(s_txn.state), rlp_txn_state_str((uint8_t)st));
    }
    s_txn.state = (uint8_t)st;
    if (bytes_written > 0) s_txn.bytes_written = bytes_written;
    if (sha_prefix) snprintf(s_txn.sha256_prefix, sizeof(s_txn.sha256_prefix), "%s", sha_prefix);
    if (key_id)     snprintf(s_txn.key_id, sizeof(s_txn.key_id), "%s", key_id);
    if (sig_status) snprintf(s_txn.sig_status, sizeof(s_txn.sig_status), "%s", sig_status);
    if (err_msg)    snprintf(s_txn.error_msg, sizeof(s_txn.error_msg), "%s", err_msg);
    txn_save();
}

void rlp_txn_commit_boot_ok(void) {
    if (s_txn.state == RLP_TXN_PENDING_VERIFY || s_txn.state == RLP_TXN_HEALTH_CHECK) {
        s_txn.state = RLP_TXN_COMMITTED;
        s_txn.error_msg[0] = '\0';
        txn_save();
        rlp_log_event(RLP_LOG_INFO, "txn", "OTA transaction COMMITTED (%s)", s_txn.target_version);
    }
}

void rlp_txn_mark_rolled_back(const char *reason) {
    s_txn.state = RLP_TXN_ROLLED_BACK;
    snprintf(s_txn.error_msg, sizeof(s_txn.error_msg), "%s", reason ? reason : "Health check failed");
    txn_save();
}
