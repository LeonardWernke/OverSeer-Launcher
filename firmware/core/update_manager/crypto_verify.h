#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    RLP_SIG_VERIFIED = 0,
    RLP_SIG_NO_PUBKEY,
    RLP_SIG_REVOKED_KEY,
    RLP_SIG_INVALID,
    RLP_SIG_ERROR,
} rlp_sig_status_t;

typedef struct {
    bool     provisioned;
    bool     pending_approval;
    bool     revoked;
    char     alg[24];            /* ECDSA-P256-SHA256 */
    char     key_id[17];         /* First 16 hex chars of SHA-256(PEM pubkey) */
    char     fingerprint[65];    /* Full SHA-256 hex fingerprint */
    char     pending_fp[17];     /* Staged key fingerprint awaiting physical approval */
    uint16_t key_version;
} rlp_key_info_t;

void rlp_crypto_recover_key_files(void);
bool rlp_crypto_has_pubkey(void);
void rlp_crypto_get_key_info(rlp_key_info_t *out);
bool rlp_crypto_is_key_revoked(const char *fp_prefix);
esp_err_t rlp_crypto_revoke_key(const char *fp_prefix);
/* Deletes the trusted signing key and refuses it from now on. Launcher updates over the internet
 * stop until another key is approved. Screen only. ESP_ERR_NOT_FOUND: there is no key. */
esp_err_t rlp_crypto_remove_key(void);

/* Protected key provisioning: Web UI stages to pending_pub.pem; physical UI approves/rejects.
 * Returns: ESP_OK staged | ESP_ERR_INVALID_ARG malformed/non-P256 |
 *          ESP_ERR_INVALID_STATE revoked | ESP_ERR_INVALID_SIZE duplicate of active key. */
esp_err_t rlp_crypto_stage_pending_pubkey(const char *pem, size_t len, char *out_fp_prefix, size_t out_len);
esp_err_t rlp_crypto_approve_pending_pubkey(void);
esp_err_t rlp_crypto_reject_pending_pubkey(void);

/* Optional root-key authorized rotation (verifies transition sig against active/root key) */
bool rlp_crypto_verify_key_rotation(const uint8_t *new_pem, size_t new_len,
                                    const uint8_t *auth_sig, size_t sig_len);

rlp_sig_status_t rlp_crypto_verify_ecdsa(
    const uint8_t sha256_digest[32],
    const uint8_t *sig_der,
    size_t sig_len);
const char *rlp_sig_status_str(rlp_sig_status_t st);
