/* PC test: settings of the WireGuard tunnel. */
#include <stdio.h>
#include <string.h>
#include "network_manager/vpn_logic.h"

static int s_bad;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); ++s_bad; } } while (0)

#define K1 "yAnz5TF+lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBmk="
#define K2 "xTIBA5rboUvnH4htodjb6e697QjLERt1NAB4mZqp8Dg="
#define IFACE "[Interface]\nPrivateKey = " K1 "\nAddress = 10.8.0.5/24\n"
#define PEER "[Peer]\nPublicKey = " K2 "\nEndpoint = home.example.org:51820\nAllowedIPs = 10.8.0.0/24\n"

static rlp_vpn_cfg_t c;
static bool says(const char *text, const char *what) {
    const char *e = rlp_vpnl_parse(text, &c);
    if (e && c.key[0]) return false; /* Nothing of a bad file may stay */
    return what ? e && strstr(e, what) : !e;
}

int main(void) {
    CHECK(says(IFACE PEER, NULL) && rlp_vpnl_valid(&c));
    CHECK(c.addr == 0x0A080005U && c.net_count == 1 && c.net[0] == 0x0A080000U && c.bits[0] == 24);
    CHECK(c.port == 51820 && !strcmp(c.host, "home.example.org") && !strcmp(c.key, K1) && !strcmp(c.peer, K2) && !c.psk[0]);
    CHECK(c.keepalive == 25 && c.on == 1);
    CHECK(sizeof(rlp_vpn_cfg_t) <= 400U);

    /* As Windows and phones write it */
    CHECK(says("\xEF\xBB\xBF# made by an app\r\n\r\n[interface]\r\n privatekey=" K1 " ; note\r\nADDRESS = fd00::2/64, 192.168.7.2/32\r\nDNS = 1.1.1.1\r\nMTU=1420\r\n"
               "[PEER]\r\nPresharedKey = " K1 "\r\nPublicKey=" K2 "\r\nAllowedIPs = 0.0.0.0/0, ::/0\r\nPersistentKeepalive = 15\r\nEndpoint = 1.2.3.4:1", NULL));
    CHECK(c.addr == 0xC0A80702U && c.net_count == 1 && c.bits[0] == 0 && c.keepalive == 15 && c.port == 1 && !strcmp(c.psk, K1));

    CHECK(says(IFACE PEER "PersistentKeepalive = 3000\n", NULL) && c.keepalive == 60);
    CHECK(says(IFACE PEER "PersistentKeepalive = off\n", NULL) && c.keepalive == 25);
    CHECK(says("", "PrivateKey") && says("hello", "WireGuard file") && says("PrivateKey = " K1, "WireGuard file"));
    CHECK(says("[Other]\n", "WireGuard file"));
    CHECK(says("[Interface]\nPrivateKey = abc\n", "PrivateKey is not"));
    CHECK(says("[Interface]\nPrivateKey = yAnz5TF+lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBml=\n", "PrivateKey is not"));
    CHECK(says("[Interface]\nPrivateKey = " K1 "\n" PEER, "Address"));
    CHECK(says("[Interface]\nPrivateKey = " K1 "\nAddress = 10.8.0.256/24\n" PEER, "Address"));
    CHECK(says("[Interface]\nPrivateKey = " K1 "\nAddress = 10.8.0.5/33\n" PEER, "Address"));
    CHECK(says(IFACE, "PublicKey"));
    CHECK(says(IFACE PEER PEER, "Only one"));
    CHECK(says(IFACE "[Peer]\nPublicKey = " K2 "\nAllowedIPs = 10.0.0.0/8\n", "Endpoint"));
    CHECK(says(IFACE "[Peer]\nPublicKey = " K2 "\nEndpoint = a:1\n", "AllowedIPs"));
    CHECK(says(IFACE "[Peer]\nEndpoint = [2001:db8::1]:51820\n", "IPv6"));
    CHECK(says(IFACE "[Peer]\nEndpoint = host\n", "port") && says(IFACE "[Peer]\nEndpoint = host:0\n", "port"));
    CHECK(says(IFACE "[Peer]\nEndpoint = host:70000\n", "port") && says(IFACE "[Peer]\nEndpoint = a b:1\n", "Endpoint cannot"));
    CHECK(says(IFACE "[Peer]\nEndpoint = \"><script>:1\n", "Endpoint cannot"));
    CHECK(says(IFACE "[Peer]\nAllowedIPs = 1.0.0.0/8,2.0.0.0/8,3.0.0.0/8,4.0.0.0/8,5.0.0.0/8\n", "Too many"));
    CHECK(says(IFACE "[Peer]\nAllowedIPs = 1.0.0\n", "AllowedIPs cannot"));
    char big[400];
    memset(big, 'a', sizeof(big) - 1U);
    big[sizeof(big) - 1U] = '\0';
    CHECK(says(big, "too long"));

    /* The network of the tunnel */
    CHECK(says(IFACE PEER, NULL));
    CHECK(rlp_vpnl_mask(&c, 0xC0A80114U) == 0xFFFFFF00U);
    CHECK(rlp_vpnl_mask(&c, 0x0A080014U) == 0xFFFFFFFFU); /* The Wi-Fi uses the same network */
    c.bits[0] = 0;
    c.net[0] = 0;
    CHECK(rlp_vpnl_mask(&c, 0xC0A80114U) == 0xFFFFFF00U); /* Never the whole internet */
    c.net[0] = 0x0B000000U;
    c.bits[0] = 8;
    CHECK(rlp_vpnl_mask(&c, 0xC0A80114U) == 0xFFFFFFFFU); /* Not our network */
    c.net[0] = 0x0A000000U;
    CHECK(rlp_vpnl_mask(&c, 0xC0A80114U) == 0xFF000000U && rlp_vpnl_mask(&c, 0x0A010101U) == 0xFFFFFFFFU);

    CHECK(says(IFACE PEER, NULL));
    rlp_vpn_cfg_t d = c;
    d.ver = 2; CHECK(!rlp_vpnl_valid(&d)); d = c;
    d.net_count = 5; CHECK(!rlp_vpnl_valid(&d)); d = c;
    d.bits[0] = 40; CHECK(!rlp_vpnl_valid(&d)); d = c;
    memset(d.host, 'a', sizeof(d.host)); CHECK(!rlp_vpnl_valid(&d)); d = c;
    memset(d.key, 'A', sizeof(d.key)); CHECK(!rlp_vpnl_valid(&d));
    memset(&d, 0, sizeof(d)); CHECK(!rlp_vpnl_valid(&d));

    printf(s_bad ? "%d FAILED\n" : "vpn_logic: all tests passed\n", s_bad);
    return s_bad != 0;
}
