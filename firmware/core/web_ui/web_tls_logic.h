#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RLP_TLS_FP_SHORT_BYTES   8
#define RLP_TLS_FP_FULL_BYTES    32
#define RLP_TLS_FP_SHORT_STR_LEN (RLP_TLS_FP_SHORT_BYTES * 3) /* "AA:BB:CC:DD:EE:FF:00:11\0" */
#define RLP_TLS_FP_FULL_STR_LEN  (RLP_TLS_FP_FULL_BYTES * 3)  /* 32 bytes, colon-separated + NUL */

/*
 * Format the first nbytes of a digest as uppercase colon-separated hex ("AB:CD:...").
 * Needs out_cap >= nbytes * 3 (nbytes must be >= 1).
 */
bool rlp_tls_format_fp(const uint8_t *digest, size_t nbytes, char *out, size_t out_cap);

bool rlp_tls_format_fp_short(const uint8_t digest[RLP_TLS_FP_FULL_BYTES],
                             char out[RLP_TLS_FP_SHORT_STR_LEN]);

bool rlp_tls_format_fp_full(const uint8_t digest[RLP_TLS_FP_FULL_BYTES],
                            char out[RLP_TLS_FP_FULL_STR_LEN]);
