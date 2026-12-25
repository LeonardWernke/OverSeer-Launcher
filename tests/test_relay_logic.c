/* PC test: address and link of the relay. */
#include <stdio.h>
#include <string.h>
#include "network_manager/relay_logic.h"

static int s_bad;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); ++s_bad; } } while (0)

static rlp_relay_cfg_t c;
static bool good(const char *t, const char *host, unsigned port, unsigned plain) {
    return !rlp_relayl_address(t, &c) && !strcmp(c.host, host) && c.port == port && c.plain == plain;
}

int main(void) {
    CHECK(good("relay.example.org", "relay.example.org", 443, 0));
    CHECK(good(" https://relay.example.org/ ", "relay.example.org", 443, 0));
    CHECK(good("wss://a-b.example:8443", "a-b.example", 8443, 0));
    CHECK(good("ws://192.168.1.20:8787/", "192.168.1.20", 8787, 1) && good("http://pc", "pc", 80, 1));
    static const char *const bad[] = { "", " ", "https://", "-a", ".a", "a b", "a:0", "a:65536", "a:99999999", "a:", "a:12x", "a/b", "a/?x", "ftp://a", "a\"b", "a%b", "user@a",
                                       "https://https://a", "[::1]" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        const bool refused = rlp_relayl_address(bad[i], &c) != NULL && !c.host[0];
        if (!refused) printf("accepted: %s\n", bad[i]);
        CHECK(refused);
    }
    char l[RLP_RELAY_HOST_MAX + 1U];
    memset(l, 'a', sizeof(l));
    l[RLP_RELAY_HOST_MAX] = '\0';
    CHECK(rlp_relayl_address(l, &c));
    l[RLP_RELAY_HOST_MAX - 1U] = '\0';
    CHECK(!rlp_relayl_address(l, &c));

    /* The longest link fits */
    char link[RLP_RELAY_LINK_MAX + 1U];
    memset(link, '!', sizeof(link));
    c.ver = c.on = 1;
    c.port = 65535;
    memset(c.secret, 0xFF, sizeof(c.secret));
    CHECK(rlp_relayl_valid(&c));
    rlp_relayl_link(&c, link);
    CHECK(strlen(link) < RLP_RELAY_LINK_MAX && link[RLP_RELAY_LINK_MAX] == '!');

    CHECK(good("ws://192.168.1.20:8787", "192.168.1.20", 8787, 1));
    for (size_t i = 0; i < sizeof(c.secret); ++i) c.secret[i] = (uint8_t)i;
    rlp_relayl_link(&c, link);
    CHECK(!strcmp(link, "http://192.168.1.20:8787/#k=AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8"));
    CHECK(good("r.example", "r.example", 443, 0));
    rlp_relayl_link(&c, link);
    CHECK(!strncmp(link, "https://r.example/#k=AAEC", 25));

    rlp_relay_cfg_t d = c;
    d.ver = 2; CHECK(!rlp_relayl_valid(&d)); d = c;
    d.on = 2; CHECK(!rlp_relayl_valid(&d)); d = c;
    d.port = 0; CHECK(!rlp_relayl_valid(&d)); d = c;
    memset(d.host, 'a', sizeof(d.host)); CHECK(!rlp_relayl_valid(&d)); d = c;
    strcpy(d.host, "a\r\nb"); CHECK(!rlp_relayl_valid(&d));
    memset(&d, 0, sizeof(d)); CHECK(!rlp_relayl_valid(&d));
    CHECK(sizeof(rlp_relay_cfg_t) == 104U); /* Stored as it is */

    printf(s_bad ? "%d FAILED\n" : "relay_logic: all tests passed\n", s_bad);
    return s_bad != 0;
}
