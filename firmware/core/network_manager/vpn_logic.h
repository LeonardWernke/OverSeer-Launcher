#pragma once
/* Settings of the WireGuard tunnel, tested on the PC (tests/test_vpn_logic.c). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RLP_VPN_CONF_MAX 1536U /* Text of a .conf file */
#define RLP_VPN_NETS     4U
#define RLP_VPN_KEY_LEN  44U   /* Base64 of 32 bytes */

/* Stored like this, as a secret. At most RLP_SECRET_MAX bytes. */
typedef struct {
    uint8_t  ver;        /* RLP_VPN_VER */
    uint8_t  on;
    uint8_t  net_count;
    uint8_t  bits[RLP_VPN_NETS];
    uint8_t  zero;
    uint16_t port;       /* Of the other end */
    uint16_t keepalive;  /* Seconds */
    uint32_t addr;       /* Of this board in the tunnel. 10.0.0.1 is 0x0A000001 */
    uint32_t net[RLP_VPN_NETS]; /* From where the other end may send */
    char     key[RLP_VPN_KEY_LEN + 1U];  /* Private key of this board */
    char     peer[RLP_VPN_KEY_LEN + 1U]; /* Public key of the other end */
    char     psk[RLP_VPN_KEY_LEN + 1U];  /* Empty: none */
    char     host[101];
} rlp_vpn_cfg_t;
#define RLP_VPN_VER 1U

/* Reads the text of a WireGuard .conf file with one peer. NULL: good. Else what is wrong. */
const char *rlp_vpnl_parse(const char *text, rlp_vpn_cfg_t *out);
bool        rlp_vpnl_valid(const rlp_vpn_cfg_t *c);

/* Netmask for the tunnel: the network of the peer that holds our address, but never a network that also
 * holds the address in the Wi-Fi, and never everything: the internet stays on the normal way. */
uint32_t rlp_vpnl_mask(const rlp_vpn_cfg_t *c, uint32_t wifi_addr);
