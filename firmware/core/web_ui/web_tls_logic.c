#include "web_ui/web_tls_logic.h"

bool rlp_tls_format_fp(const uint8_t *digest, size_t nbytes, char *out, size_t out_cap) {
    static const char kHex[] = "0123456789ABCDEF";
    if (!digest || !out || nbytes == 0 || out_cap < nbytes * 3) {
        if (out && out_cap > 0) out[0] = '\0';
        return false;
    }
    size_t pos = 0;
    for (size_t i = 0; i < nbytes; ++i) {
        if (i > 0) out[pos++] = ':';
        out[pos++] = kHex[(digest[i] >> 4) & 0x0FU];
        out[pos++] = kHex[digest[i] & 0x0FU];
    }
    out[pos] = '\0';
    return true;
}

bool rlp_tls_format_fp_short(const uint8_t digest[RLP_TLS_FP_FULL_BYTES],
                             char out[RLP_TLS_FP_SHORT_STR_LEN]) {
    return rlp_tls_format_fp(digest, RLP_TLS_FP_SHORT_BYTES, out, RLP_TLS_FP_SHORT_STR_LEN);
}

bool rlp_tls_format_fp_full(const uint8_t digest[RLP_TLS_FP_FULL_BYTES],
                            char out[RLP_TLS_FP_FULL_STR_LEN]) {
    return rlp_tls_format_fp(digest, RLP_TLS_FP_FULL_BYTES, out, RLP_TLS_FP_FULL_STR_LEN);
}
