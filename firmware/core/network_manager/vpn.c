#include "network_manager/vpn.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include "configuration_manager/configuration_manager.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "logging_manager/logging_manager.h"
#include "lwip/dns.h"
#include "lwip/ip.h"
#include "lwip/netif.h"
#include "mbedtls/platform_util.h"
#include "network_manager/http_stream.h"
#include "network_manager/network_manager.h"
#include "network_manager/vpn_logic.h"
#include "vault/vault_board.h"
#include "wireguard.h"
#include "wireguardif.h"

#define CRASH_US   120000000LL
#define CLOCK_OK   1700000000
#define LOOKUP_US  15000000LL
#define SILENT_US  240000000LL /* Then the address of the other end may have changed */

static SemaphoreHandle_t s_lock;  /* Settings, and start and stop */
static rlp_vpn_cfg_t     s_cfg;
static bool              s_loaded, s_running;
static volatile rlp_vpn_state_t s_state;
static int64_t           s_since;
static struct netif      s_if;
static uint8_t           s_peer = WIREGUARDIF_INVALID_INDEX;
static uint8_t           s_psk[32];

/* Written by the network task */
static volatile enum { DNS_IDLE = 0, DNS_ASKED, DNS_GOOD, DNS_BAD } s_dns;
static ip_addr_t s_remote;

static void lock(void) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void unlock(void) { xSemaphoreGive(s_lock); }

static void load(void) {
    if (s_loaded || rlp_vault_locked()) return;
    s_loaded = true;
    if (!rlp_sec_get_vpn(&s_cfg, sizeof(s_cfg)) || !rlp_vpnl_valid(&s_cfg)) mbedtls_platform_zeroize(&s_cfg, sizeof(s_cfg));
}

/* ---- In the network task ---- */

static void dns_done(const char *name, const ip_addr_t *a, void *arg) {
    (void)name; (void)arg;
    if (s_dns != DNS_ASKED) return;
    if (a) s_remote = *a;
    s_dns = a ? DNS_GOOD : DNS_BAD;
}

static esp_err_t in_lookup(void *arg) {
    (void)arg;
    s_dns = DNS_ASKED;
    ip_addr_t a;
    const err_t e = dns_gethostbyname(s_cfg.host, &a, dns_done, NULL);
    if (e == ERR_OK) dns_done(NULL, &a, NULL);
    else if (e != ERR_INPROGRESS) s_dns = DNS_BAD;
    return ESP_OK;
}

static ip4_addr_t ip4(uint32_t host_order) {
    ip4_addr_t a = { .addr = lwip_htonl(host_order) };
    return a;
}

static esp_err_t in_stop(void *arg) {
    (void)arg;
    if (s_if.state) {
        netif_set_down(&s_if);
        if (s_peer != WIREGUARDIF_INVALID_INDEX) {
            wireguardif_disconnect(&s_if, s_peer);
            wireguardif_remove_peer(&s_if, s_peer);
        }
        wireguardif_shutdown(&s_if);
        netif_remove(&s_if);
        mbedtls_platform_zeroize(s_if.state, sizeof(struct wireguard_device));
        wireguardif_fini(&s_if);
    }
    s_peer = WIREGUARDIF_INVALID_INDEX;
    mbedtls_platform_zeroize(s_psk, sizeof(s_psk));
    return ESP_OK;
}

static esp_err_t in_start(void *arg) {
    const uint32_t wifi = *(const uint32_t *)arg;
    struct wireguardif_init_data init = { .private_key = s_cfg.key, .listen_port = WIREGUARDIF_DEFAULT_PORT };
    const ip4_addr_t addr = ip4(s_cfg.addr), mask = ip4(rlp_vpnl_mask(&s_cfg, wifi)), none = { 0 };
    memset(&s_if, 0, sizeof(s_if));
    if (!netif_add(&s_if, &addr, &mask, &none, &init, wireguardif_init, ip_input)) {
        s_if.state = NULL;
        return ESP_FAIL;
    }
    netif_set_up(&s_if);
    struct wireguardif_peer p;
    wireguardif_peer_init(&p);
    p.public_key = s_cfg.peer;
    size_t n = sizeof(s_psk);
    if (s_cfg.psk[0] && wireguard_base64_decode(s_cfg.psk, s_psk, &n) && n == sizeof(s_psk)) p.preshared_key = s_psk;
    p.endpoint_ip = s_remote;
    p.endport_port = s_cfg.port;
    p.keep_alive = s_cfg.keepalive;
    ip_addr_copy_from_ip4(p.allowed_ip, ip4(s_cfg.net[0]));
    ip_addr_copy_from_ip4(p.allowed_mask, ip4(s_cfg.bits[0] ? 0xFFFFFFFFU << (32U - s_cfg.bits[0]) : 0U));
    err_t e = wireguardif_add_peer(&s_if, &p, &s_peer);
    for (int i = 1; e == ERR_OK && i < s_cfg.net_count; ++i) {
        ip_addr_t a, m;
        ip_addr_copy_from_ip4(a, ip4(s_cfg.net[i]));
        ip_addr_copy_from_ip4(m, ip4(s_cfg.bits[i] ? 0xFFFFFFFFU << (32U - s_cfg.bits[i]) : 0U));
        e = wireguardif_add_allowed_ip(&s_if, s_peer, a, m);
    }
    if (e == ERR_OK) e = wireguardif_connect(&s_if, s_peer);
    if (e == ERR_OK) return ESP_OK;
    in_stop(NULL);
    return ESP_FAIL;
}

static esp_err_t in_is_up(void *arg) {
    (void)arg;
    return s_if.state && wireguardif_peer_is_up(&s_if, s_peer, NULL, NULL) == ERR_OK ? ESP_OK : ESP_FAIL;
}

/* ---- Outside ---- */

/* With the lock */
static void stop(void) {
    if (s_running) esp_netif_tcpip_exec(in_stop, NULL);
    s_running = false;
    s_dns = DNS_IDLE;
}

static void go(rlp_vpn_state_t s) {
    if (s == s_state) return;
    if (s == RLP_VPN_UP) rlp_log_event(RLP_LOG_INFO, "vpn", "Tunnel is up");
    else if (s_state == RLP_VPN_UP) rlp_log_event(RLP_LOG_WARN, "vpn", "Tunnel is down");
    s_state = s;
    s_since = esp_timer_get_time();
}

static void step(void) {
    load();
    rlp_net_status_t ns;
    rlp_net_get_status(&ns);
    if (rlp_vpn_is_on() && ns.connected && time(NULL) < CLOCK_OK) rlp_http_ensure_sntp(0);
    const int64_t now = esp_timer_get_time();
    if (s_cfg.ver == 0U || s_cfg.on == 0U || !rlp_vault_net_ok() || !ns.connected || time(NULL) < CLOCK_OK) {
        stop();
        go(s_cfg.ver == 0U ? RLP_VPN_NONE : s_cfg.on == 0U ? RLP_VPN_OFF : !ns.connected || !rlp_vault_net_ok() ? RLP_VPN_WAIT_NET
                                                                                                             : RLP_VPN_WAIT_TIME);
        return;
    }
    if (now < CRASH_US && esp_reset_reason() == ESP_RST_PANIC) return go(RLP_VPN_WAIT_CRASH);
    if (!s_running) {
        if (s_state != RLP_VPN_LOOKUP) {
            go(RLP_VPN_LOOKUP);
            esp_netif_tcpip_exec(in_lookup, NULL);
        } else if (s_dns == DNS_GOOD) {
            uint32_t wifi = lwip_ntohl(esp_ip4addr_aton(ns.ip));
            s_running = esp_netif_tcpip_exec(in_start, &wifi) == ESP_OK;
            if (s_running) go(RLP_VPN_CALLING);
            else s_dns = DNS_BAD;
        } else if (now - s_since > LOOKUP_US) {
            s_state = RLP_VPN_WAIT_NET; /* Ask again */
        }
        return;
    }
    if (esp_netif_tcpip_exec(in_is_up, NULL) == ESP_OK) {
        go(RLP_VPN_UP);
    } else {
        go(RLP_VPN_CALLING);
        if (now - s_since > SILENT_US) {
            stop();
            s_state = RLP_VPN_WAIT_NET;
        }
    }
}

void rlp_vpn_tick(void) {
    lock();
    step();
    unlock();
}

void rlp_vpn_down(void) {
    lock();
    stop();
    if (s_state > RLP_VPN_OFF) go(RLP_VPN_WAIT_NET);
    unlock();
}

static esp_err_t save(void) {
    const esp_err_t err = rlp_sec_set_vpn(s_cfg.ver == 0U ? NULL : &s_cfg, sizeof(s_cfg));
    stop();
    s_state = RLP_VPN_WAIT_NET; /* The next step looks at everything again */
    if (err != ESP_OK) s_loaded = false;
    return err;
}

const char *rlp_vpn_set_conf(const char *text) {
    if (rlp_vault_locked()) return "The vault is locked";
    rlp_vpn_cfg_t c;
    const char *bad = rlp_vpnl_parse(text, &c);
    if (!bad) {
        lock();
        s_cfg = c;
        s_loaded = true;
        if (save() != ESP_OK) bad = "Not saved";
        unlock();
    }
    mbedtls_platform_zeroize(&c, sizeof(c));
    return bad;
}

esp_err_t rlp_vpn_enable(bool on) {
    lock();
    load();
    esp_err_t err = ESP_ERR_NOT_FOUND;
    if (s_cfg.ver != 0U) {
        s_cfg.on = on ? 1 : 0;
        err = save();
    }
    unlock();
    return err;
}

esp_err_t rlp_vpn_forget(void) {
    lock();
    mbedtls_platform_zeroize(&s_cfg, sizeof(s_cfg));
    s_loaded = true;
    const esp_err_t err = save();
    unlock();
    return err;
}

bool rlp_vpn_is_on(void) { return s_cfg.ver != 0U && s_cfg.on != 0U; }

void rlp_vpn_get(rlp_vpn_status_t *out) {
    lock();
    load();
    memset(out, 0, sizeof(*out));
    out->state = s_cfg.ver == 0U ? RLP_VPN_NONE : s_cfg.on == 0U ? RLP_VPN_OFF : s_state;
    if (s_cfg.ver != 0U) {
        const uint32_t a = s_cfg.addr;
        snprintf(out->ip, sizeof(out->ip), "%u.%u.%u.%u", (unsigned)(a >> 24), (unsigned)(a >> 16 & 255U),
                 (unsigned)(a >> 8 & 255U), (unsigned)(a & 255U));
        memcpy(out->host, s_cfg.host, sizeof(out->host));
    }
    unlock();
}

const char *rlp_vpn_state_text(rlp_vpn_state_t s) {
    static const char *const k[] = { "Not set up", "Off", "Waits for Wi-Fi", "Waits 2 minutes after a crash", "Waits for the clock", "Looks up the address",
                                     "No answer yet", "Connected" };
    return (unsigned)s < sizeof(k) / sizeof(k[0]) ? k[s] : "";
}
