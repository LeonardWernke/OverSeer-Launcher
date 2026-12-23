#include "update_manager/pem_text.h"

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool rlp_pem_normalize(const char *in, size_t len, uint8_t *out, size_t cap, size_t *out_len) {
    if (!in || !out || cap < 3) return false;
    while (len > 0 && is_space(in[len - 1])) --len;
    while (len > 0 && is_space(in[0])) { ++in; --len; }
    if (len == 0) return false;

    size_t n = 0;
    for (size_t i = 0; i < len; ++i) {
        if (in[i] == '\r') continue;
        if (n + 2 >= cap) return false; /* Room for the final newline and NUL */
        out[n++] = (uint8_t)in[i];
    }
    out[n++] = '\n';
    out[n] = '\0';
    if (out_len) *out_len = n;
    return true;
}
