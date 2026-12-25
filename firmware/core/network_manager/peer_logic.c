#include "network_manager/peer_logic.h"

#include <ctype.h>
#include <string.h>

bool rlp_peerl_host(const char *in, char out[RLP_PEER_HOST_MAX]) {
    while (*in == ' ') ++in;
    if (strncmp(in, "https://", 8) == 0) in += 8;
    size_t n = 0;
    for (; isalnum((unsigned char)in[n]) || in[n] == '.' || in[n] == '-'; ++n) {
        if (n + 1U >= RLP_PEER_HOST_MAX) return false;
        out[n] = in[n];
    }
    out[n] = '\0';
    in += n;
    if (*in == '/') ++in;
    while (*in == ' ') ++in;
    return n > 0U && *in == '\0';
}

bool rlp_peerl_put_path(const char *name, char *out, size_t cap) {
    static const char kHex[] = "0123456789ABCDEF", kPre[] = "/api/fs/put?new=1&path=/sdcard/";
    size_t n = sizeof(kPre) - 1U;
    if (cap <= n || name[0] == '\0') return false;
    memcpy(out, kPre, n);
    for (; *name; ++name) {
        const uint8_t c = (uint8_t)*name;
        if (n + 4U > cap) return false;
        if (isalnum(c) || c == '.' || c == '-' || c == '_') {
            out[n++] = (char)c;
        } else {
            out[n++] = '%';
            out[n++] = kHex[c >> 4];
            out[n++] = kHex[c & 15U];
        }
    }
    out[n] = '\0';
    return true;
}

bool rlp_peerl_hex(const char *json, const char *key, char *out, size_t cap) {
    const size_t kl = strlen(key);
    for (const char *p = json; (p = strstr(p, key)) != NULL; p += kl) {
        if (p == json || p[-1] != '"' || strncmp(p + kl, "\":\"", 3) != 0) continue;
        p += kl + 3U;
        size_t n = 0;
        for (; isxdigit((unsigned char)p[n]) && n + 1U < cap; ++n) out[n] = p[n];
        out[n] = '\0';
        return n > 0U && p[n] == '"';
    }
    return false;
}

void rlp_peerl_begin(rlp_peer_dec_t *d, uint8_t *out, uint32_t cap) {
    memset(d, 0, sizeof(*d));
    d->out = out;
    d->cap = cap;
}

/* The next pixel byte */
static void pixel(rlp_peer_dec_t *d, uint8_t c) {
    d->val[d->half++] = c;
    if (d->half < 2U) return;
    d->half = 0;
    uint32_t n = 1;
    if (d->same) n = d->run;
    if (d->px + n > d->want) {
        d->bad = true;
        return;
    }
    d->run = (uint8_t)(d->run - n);
    for (uint8_t *o = d->out + d->px * 2U, *end = o + n * 2U; o < end; o += 2) {
        o[0] = d->val[0];
        o[1] = d->val[1];
    }
    d->px += n;
}

size_t rlp_peerl_feed(rlp_peer_dec_t *d, const uint8_t *in, size_t n, bool *full) {
    size_t i = 0;
    *full = false;
    while (i < n && !d->bad) {
        const uint8_t c = in[i++];
        if (!d->in_band) {
            const bool head = d->got < sizeof(d->head);
            if (head) d->head[d->got] = c;
            else d->band[d->got - sizeof(d->head)] = c;
            ++d->got;
            if (d->got == sizeof(d->head)) {
                if (rlp_peerl_w(d) == 0U || rlp_peerl_w(d) > RLP_PEER_W_MAX || rlp_peerl_h(d) == 0U || rlp_peerl_h(d) > RLP_PEER_W_MAX) d->bad = true;
            } else if (d->got == sizeof(d->head) + sizeof(d->band)) {
                d->left = (uint32_t)(d->band[2] | d->band[3] << 8);
                d->want = (uint32_t)d->band[1] * rlp_peerl_w(d);
                d->px = 0;
                d->run = 0;
                d->half = 0;
                d->in_band = true;
                if (d->band[1] == 0U || d->band[1] > RLP_PEER_LINES || rlp_peerl_y(d) + d->band[1] > rlp_peerl_h(d) ||
                    d->want * 2U > d->cap || d->left == 0U) d->bad = true;
            }
            continue;
        }
        --d->left;
        if (d->run == 0U) {
            d->same = c < 128U;
            d->run = (uint8_t)(d->same ? c + 1U : c - 127U);
        } else {
            pixel(d, c);
        }
        if (d->left == 0U && !d->bad) {
            if (d->px != d->want || d->run != 0U || d->half != 0U) {
                d->bad = true;
                break;
            }
            d->in_band = false;
            d->got = sizeof(d->head);
            *full = true;
            break;
        }
    }
    return i;
}

rlp_peer_fit_t rlp_peerl_fit(uint16_t w, uint16_t h, uint16_t dw, uint16_t dh) {
    rlp_peer_fit_t f = { 0, 0, dw, dh };
    if (w == 0U || h == 0U) return f;
    if ((uint32_t)dw * h > (uint32_t)dh * w) f.w = (uint16_t)((uint32_t)dh * w / h);
    else f.h = (uint16_t)((uint32_t)dw * h / w);
    f.x = (uint16_t)((dw - f.w) / 2U);
    f.y = (uint16_t)((dh - f.h) / 2U);
    return f;
}
