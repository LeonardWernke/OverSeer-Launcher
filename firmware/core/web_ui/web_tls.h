#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "web_ui/web_tls_logic.h"

/*
 * Ensure the per-device TLS identity (ECDSA P-256 key + self-signed X.509 v3 cert)
 * is loaded and validated. Non-blocking: starts a one-shot 8 KB task and returns
 * ESP_ERR_INVALID_STATE until ready. On failure, logs once and retries every 60 s.
 */
esp_err_t rlp_web_tls_ensure_ready(void);
/* Overwrites the private key in RAM, just before a restart. */
void rlp_web_tls_forget_secrets(void);
bool      rlp_web_tls_is_ready(void);

const uint8_t *rlp_web_tls_cert_der(size_t *out_len);
const uint8_t *rlp_web_tls_key_der(size_t *out_len);

bool rlp_web_tls_get_fp_short(char out[RLP_TLS_FP_SHORT_STR_LEN]);
bool rlp_web_tls_get_fp_full(char out[RLP_TLS_FP_FULL_STR_LEN]);
bool rlp_web_tls_get_fp_bytes(uint8_t out[RLP_TLS_FP_FULL_BYTES]);
