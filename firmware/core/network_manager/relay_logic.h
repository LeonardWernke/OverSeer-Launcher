#pragma once
/* Settings of the relay, see relay.h. No hardware, tested on the PC. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RLP_RELAY_HOST_MAX 65U
#define RLP_RELAY_LINK_MAX 136U

typedef struct {
    uint8_t  ver;        /* 1. 0: no settings */
    uint8_t  on;
    uint8_t  plain;      /* Without TLS, for a relay at home. What goes through is encrypted anyway */
    uint8_t  unused;
    uint16_t port;
    char     host[RLP_RELAY_HOST_MAX];
    uint8_t  secret[32]; /* Known to the board and to whoever has the link */
} rlp_relay_cfg_t;

/* "relay.example.org", "https://relay.example.org:8443/", "ws://192.168.1.20:8787". Fills host, port and plain.
 * NULL: good. Else what is wrong. */
const char *rlp_relayl_address(const char *text, rlp_relay_cfg_t *c);
bool        rlp_relayl_valid(const rlp_relay_cfg_t *c);
/* The address for a browser, with the key. Whoever has it still needs the PIN. */
void        rlp_relayl_link(const rlp_relay_cfg_t *c, char out[RLP_RELAY_LINK_MAX]);
