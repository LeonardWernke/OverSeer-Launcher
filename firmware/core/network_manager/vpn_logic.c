#include "network_manager/vpn_logic.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static bool key_ok(const char *k) {
    if (strlen(k) != RLP_VPN_KEY_LEN || k[43] != '=') return false;
    for (int i = 0; i < 43; ++i) {
        if (!isalnum((unsigned char)k[i]) && k[i] != '+' && k[i] != '/') return false;
    }
    return strchr("AEIMQUYcgkosw048", k[42]) != NULL; /* The last two bits are not part of the 32 bytes */
}

static bool host_ok(const char *h) {
    if (h[0] == '\0') return false;
    for (; *h; ++h) if (!isalnum((unsigned char)*h) && *h != '.' && *h != '-' && *h != '_') return false;
    return true;
}

/* "10.1.2.3" or "10.1.2.3/24" up to the end of the text */
static bool ipv4(const char *s, uint32_t *addr, uint8_t *bits) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        if (!isdigit((unsigned char)*s)) return false;
        char *end;
        const unsigned long n = strtoul(s, &end, 10);
        if (n > 255UL || end - s > 3) return false;
        v = (v << 8) | (uint32_t)n;
        s = end;
        if (i < 3 && *s++ != '.') return false;
    }
    *bits = 32;
    if (*s == '/') {
        char *end;
        const unsigned long n = strtoul(++s, &end, 10);
        if (end == s || n > 32UL) return false;
        *bits = (uint8_t)n;
        s = end;
    }
    *addr = v;
    return *s == '\0';
}

static uint32_t mask_of(uint8_t bits) { return bits == 0U ? 0U : 0xFFFFFFFFU << (32U - bits); }

/* Cuts spaces at both ends, and a comment. */
static char *trim(char *s) {
    s[strcspn(s, "#;")] = '\0';
    while (isspace((unsigned char)*s)) ++s;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = '\0';
    return s;
}

static bool number(const char *s, unsigned long max, uint16_t *out) {
    char *end;
    const unsigned long n = strtoul(s, &end, 10);
    if (end == s || *end != '\0' || n > max) return false;
    *out = (uint16_t)n;
    return true;
}

static const char *take(rlp_vpn_cfg_t *c, int part, const char *key, char *val, bool *addr) {
    uint32_t a;
    uint8_t bits;
    if (part == 1 && strcasecmp(key, "PrivateKey") == 0) {
        if (!key_ok(val)) return "PrivateKey is not a key";
        memcpy(c->key, val, sizeof(c->key));
    } else if (part == 1 && strcasecmp(key, "Address") == 0) {
        for (char *t = val, *n; t && !*addr; t = n) {
            if ((n = strchr(t, ',')) != NULL) *n++ = '\0';
            if (ipv4(trim(t), &a, &bits) && a != 0U) {
                c->addr = a;
                *addr = true;
            }
        }
    } else if (part == 2 && strcasecmp(key, "PublicKey") == 0) {
        if (!key_ok(val)) return "PublicKey is not a key";
        memcpy(c->peer, val, sizeof(c->peer));
    } else if (part == 2 && strcasecmp(key, "PresharedKey") == 0) {
        if (!key_ok(val)) return "PresharedKey is not a key";
        memcpy(c->psk, val, sizeof(c->psk));
    } else if (part == 2 && strcasecmp(key, "AllowedIPs") == 0) {
        for (char *t = val, *n; t; t = n) {
            if ((n = strchr(t, ',')) != NULL) *n++ = '\0';
            t = trim(t);
            if (strchr(t, ':') || *t == '\0') continue; /* IPv6 */
            if (!ipv4(t, &a, &bits)) return "AllowedIPs cannot be read";
            if (c->net_count >= RLP_VPN_NETS) return "Too many AllowedIPs. At most 4 IPv4 networks";
            c->net[c->net_count] = a & mask_of(bits);
            c->bits[c->net_count++] = bits;
        }
    } else if (part == 2 && strcasecmp(key, "Endpoint") == 0) {
        char *colon = strrchr(val, ':');
        if (val[0] == '[') return "Endpoint: IPv6 does not work here. Use a name or an IPv4 address";
        if (!colon || !number(colon + 1, 65535UL, &c->port) || c->port == 0U) return "Endpoint has no port";
        *colon = '\0';
        if (strlen(val) >= sizeof(c->host) || !host_ok(val)) return "Endpoint cannot be read";
        memcpy(c->host, val, strlen(val) + 1U);
    } else if (part == 2 && strcasecmp(key, "PersistentKeepalive") == 0) {
        if (strcasecmp(val, "off") != 0 && !number(val, 65535UL, &c->keepalive)) return "PersistentKeepalive cannot be read";
    }
    return NULL; /* Other lines, such as DNS, are not needed */
}

const char *rlp_vpnl_parse(const char *text, rlp_vpn_cfg_t *out) {
    memset(out, 0, sizeof(*out));
    int part = 0; /* 1 Interface, 2 Peer */
    bool addr = false, peer = false;
    char line[200];
    const char *err = NULL;
    if ((uint8_t)text[0] == 0xEFU && (uint8_t)text[1] == 0xBBU && (uint8_t)text[2] == 0xBFU) text += 3; /* Windows editors */
    while (*text && !err) {
        const size_t n = strcspn(text, "\r\n");
        if (n >= sizeof(line)) {
            err = "A line is too long";
            break;
        }
        memcpy(line, text, n);
        line[n] = '\0';
        text += n;
        while (*text == '\r' || *text == '\n') ++text;
        char *l = trim(line);
        if (*l == '\0') continue;
        if (*l == '[') {
            if (strcasecmp(l, "[Interface]") == 0) part = 1;
            else if (strcasecmp(l, "[Peer]") == 0 && !peer) part = 2, peer = true;
            else err = peer ? "Only one [Peer] is possible" : "This is not a WireGuard file";
            continue;
        }
        char *eq = strchr(l, '=');
        if (!eq || part == 0) {
            err = "This is not a WireGuard file";
            break;
        }
        *eq = '\0';
        err = take(out, part, trim(l), trim(eq + 1), &addr);
    }
    volatile char *z = line; /* It held the private key */
    for (size_t i = 0; i < sizeof(line); ++i) z[i] = '\0';
    if (!err) {
        err = !out->key[0]          ? "PrivateKey is missing"
              : !addr               ? "Address with an IPv4 address is missing"
              : !out->peer[0]       ? "PublicKey is missing"
              : !out->host[0]       ? "Endpoint is missing"
              : out->net_count == 0U ? "AllowedIPs with an IPv4 network is missing"
                                    : NULL;
    }
    if (err) {
        memset(out, 0, sizeof(*out));
        return err;
    }
    /* A router forgets the way back after about 30 seconds without a packet */
    if (out->keepalive == 0U) out->keepalive = 25;
    if (out->keepalive > 60U) out->keepalive = 60; /* The library subtracts it from the life of a key */
    out->ver = RLP_VPN_VER;
    out->on = 1;
    return NULL;
}

bool rlp_vpnl_valid(const rlp_vpn_cfg_t *c) {
    if (c->ver != RLP_VPN_VER || c->net_count == 0U || c->net_count > RLP_VPN_NETS || c->port == 0U || c->addr == 0U) return false;
    for (int i = 0; i < c->net_count; ++i) if (c->bits[i] > 32U) return false;
    if (!memchr(c->host, '\0', sizeof(c->host)) || c->key[RLP_VPN_KEY_LEN] || c->peer[RLP_VPN_KEY_LEN] || c->psk[RLP_VPN_KEY_LEN]) return false;
    return key_ok(c->key) && key_ok(c->peer) && (c->psk[0] == '\0' || key_ok(c->psk)) && host_ok(c->host);
}

uint32_t rlp_vpnl_mask(const rlp_vpn_cfg_t *c, uint32_t wifi_addr) {
    uint8_t best = 32;
    for (int i = 0; i < c->net_count; ++i) {
        const uint8_t b = c->bits[i] == 0U ? 24U : c->bits[i];
        const uint32_t net = c->bits[i] == 0U ? c->addr & mask_of(24) : c->net[i];
        if ((c->addr & mask_of(b)) != net || (wifi_addr & mask_of(b)) == net) continue;
        if (b < best) best = b;
    }
    return mask_of(best);
}
