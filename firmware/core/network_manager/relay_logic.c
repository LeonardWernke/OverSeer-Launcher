#include "network_manager/relay_logic.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static bool host_ok(const char *h) {
    if (!h[0] || h[0] == '.' || h[0] == '-') return false;
    for (; *h; ++h) if (!isalnum((unsigned char)*h) && *h != '.' && *h != '-') return false;
    return true;
}

const char *rlp_relayl_address(const char *text, rlp_relay_cfg_t *c) {
    static const struct { const char *name; uint8_t plain; } kStart[] = { { "https://", 0 }, { "wss://", 0 }, { "http://", 1 }, { "ws://", 1 } };
    static const char *const kBad = "This is not an address";
    c->host[0] = '\0';
    while (*text == ' ') ++text;
    c->plain = 0;
    for (size_t i = 0; i < sizeof(kStart) / sizeof(kStart[0]); ++i) {
        const size_t n = strlen(kStart[i].name);
        if (strncmp(text, kStart[i].name, n) != 0) continue;
        text += n;
        c->plain = kStart[i].plain;
        break;
    }
    const size_t n = strcspn(text, ":/ ");
    if (n >= sizeof(c->host)) return "This address is too long";
    char host[RLP_RELAY_HOST_MAX];
    memcpy(host, text, n);
    host[n] = '\0';
    if (!host_ok(host)) return kBad;
    text += n;
    uint32_t port = c->plain ? 80U : 443U;
    if (*text == ':') {
        port = 0;
        size_t digits = 0;
        for (++text; isdigit((unsigned char)*text) && digits < 6U; ++text, ++digits) port = port * 10U + (uint32_t)(*text - '0');
        if (port == 0U || port > 65535U) return kBad;
    }
    if (*text == '/') ++text;
    while (*text == ' ') ++text;
    if (*text) return "Only the address of the relay, without a path";
    memcpy(c->host, host, n + 1U);
    c->port = (uint16_t)port;
    return NULL;
}

bool rlp_relayl_valid(const rlp_relay_cfg_t *c) {
    return c->ver == 1U && c->on <= 1U && c->plain <= 1U && c->port != 0U && memchr(c->host, '\0', sizeof(c->host)) && host_ok(c->host);
}

void rlp_relayl_link(const rlp_relay_cfg_t *c, char out[RLP_RELAY_LINK_MAX]) {
    static const char kSet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    char port[8] = "";
    if (c->port != (c->plain ? 80U : 443U)) snprintf(port, sizeof(port), ":%u", (unsigned)c->port);
    size_t n = (size_t)snprintf(out, RLP_RELAY_LINK_MAX, "http%s://%s%s/#k=", c->plain ? "" : "s", c->host, port);
    for (size_t i = 0; i < sizeof(c->secret); i += 3U) {
        const size_t left = sizeof(c->secret) - i;
        const uint32_t v = (uint32_t)c->secret[i] << 16 | (left > 1U ? (uint32_t)c->secret[i + 1U] << 8 : 0U) | (left > 2U ? c->secret[i + 2U] : 0U);
        for (size_t k = 0; k < (left > 2U ? 4U : left + 1U); ++k) out[n++] = kSet[v >> (18U - 6U * k) & 63U];
    }
    out[n] = '\0';
}
