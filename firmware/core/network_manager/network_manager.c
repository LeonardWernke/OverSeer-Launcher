#include "network_manager/network_manager.h"
#include "network_manager/vpn.h"
#include "network_manager/http_stream.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "configuration_manager/configuration_manager.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "app_manager/app_prefs.h"
#include "logging_manager/logging_manager.h"
#include "nvs.h"
#include "mbedtls/sha256.h"
#include "network_manager/network_logic.h"
#include "nvs_flash.h"
#include "mbedtls/platform_util.h"
#include "rlp_brand.h"
#include "vault/vault_board.h"
#include "web_ui/web_server.h"

static SemaphoreHandle_t s_lock = NULL;
static rlp_net_status_t  s_status;
static rlp_wifi_ap_t     s_aps[RLP_MAX_WIFI_SCAN];
static size_t            s_ap_count = 0;
static esp_netif_t      *s_sta_netif = NULL;
static esp_netif_t      *s_ap_netif = NULL;
static bool              s_ap_active = false;
static char              s_ap_ssid[33];
static char              s_ap_pass[RLP_AP_PASS_MAX + 1U];
static char              s_ap_ip[16];
static bool              s_user_disconnected = false;
static uint8_t           s_retry_cnt = 0;
static esp_timer_handle_t s_retry_timer = NULL;
static esp_timer_handle_t s_ap_timer = NULL;
static volatile bool     s_finding = false; /* A scan that looks for a saved network */
static uint8_t           s_find_ch = 0;     /* Channel of that scan, 0 = all */
static uint8_t           s_last_ch = 0;     /* Where the last network was */

#define SEC_NS   "rlp_sec"
#define FIND_MAX 40U /* Networks looked at when searching for a saved one */

/* ---- private hardware address ----
 * The address is made from a secret of this board and the name of the network: always the same in
 * one network, so the router knows the board again, and another one in every other network. */
static void make_mac(const char *purpose, uint8_t mac[6]) {
    uint8_t key[16];
    nvs_handle_t h = 0;
    bool have = false;
    if (rlp_vault_on()) {
        size_t len = sizeof(key);
        const esp_err_t err = rlp_vault_get(RLP_SECRET_MAC, key, &len);
        have = err == ESP_OK && len == sizeof(key);
        if (!have && (err == ESP_ERR_NOT_FOUND || err == ESP_ERR_INVALID_CRC)) {
            have = rlp_vault_random(key, sizeof(key)) == ESP_OK && rlp_vault_set(RLP_SECRET_MAC, key, sizeof(key)) == ESP_OK;
        }
    } else if (nvs_open(SEC_NS, NVS_READWRITE, &h) == ESP_OK) {
        size_t len = sizeof(key);
        have = nvs_get_blob(h, "mac_key", key, &len) == ESP_OK && len == sizeof(key);
        if (!have) {
            rlp_vault_fill_random(key, sizeof(key));
            have = nvs_set_blob(h, "mac_key", key, sizeof(key)) == ESP_OK && nvs_commit(h) == ESP_OK;
        }
        nvs_close(h);
    }
    if (!have) rlp_vault_fill_random(key, sizeof(key));
    uint8_t d[32];
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    mbedtls_sha256_update(&c, key, sizeof(key));
    mbedtls_sha256_update(&c, (const uint8_t *)purpose, strlen(purpose));
    mbedtls_sha256_finish(&c, d);
    mbedtls_sha256_free(&c);
    memcpy(mac, d, 6);
    mbedtls_platform_zeroize(key, sizeof(key));
    rlp_netl_local_mac(mac);
}

/* ESP-IDF takes a new address only while Wi-Fi is stopped, and the network stack reads it at the
 * start. A running hotspot is gone for a moment; its users come back by themselves. */
static esp_err_t change_sta_mac(const uint8_t mac[6]) {
    uint8_t now[6];
    if (esp_wifi_get_mac(WIFI_IF_STA, now) == ESP_OK && memcmp(now, mac, 6) == 0) return ESP_OK;
    if (!s_status.initialized) return esp_wifi_set_mac(WIFI_IF_STA, mac); /* Not started yet */
    esp_err_t err = esp_wifi_stop();
    if (err == ESP_OK) err = esp_wifi_set_mac(WIFI_IF_STA, mac);
    const esp_err_t back = esp_wifi_start();
    return err != ESP_OK ? err : back;
}

/* Only while Wi-Fi is stopped. */
static void set_ap_mac(void) {
    uint8_t mac[6];
    if (rlp_pref_get(RLP_PREF_PRIVATE_MAC) != 0U) make_mac("hotspot", mac);
    else esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    esp_err_t err = esp_wifi_set_mac(WIFI_IF_AP, mac);
    esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) rlp_log_event(RLP_LOG_WARN, "net", "Hotspot address not changed: %s", esp_err_to_name(err));
}

/* ssid NULL: a random address, for scans. */
static void set_sta_mac(const char *ssid) {
    uint8_t mac[6];
    if (rlp_pref_get(RLP_PREF_PRIVATE_MAC) == 0U) {
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
    } else if (ssid) {
        char what[40];
        snprintf(what, sizeof(what), "sta:%s", ssid);
        make_mac(what, mac);
    } else {
        rlp_vault_fill_random(mac, sizeof(mac));
        rlp_netl_local_mac(mac);
    }
    esp_err_t err = change_sta_mac(mac);
    if (err != ESP_OK) rlp_log_event(RLP_LOG_WARN, "net", "Address not changed: %s", esp_err_to_name(err));
}

/* channel 0: search all of them. */
static esp_err_t join(const char *ssid, const char *password, uint8_t channel) {
    wifi_config_t wc = {0};
    wc.sta.channel = channel;
    /* Both fields may be completely full: no end mark then. */
    memcpy(wc.sta.ssid, ssid, strnlen(ssid, sizeof(wc.sta.ssid)));
    if (password) memcpy(wc.sta.password, password, strnlen(password, sizeof(wc.sta.password)));
    wc.sta.threshold.authmode = (password && password[0]) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    set_sta_mac(ssid);
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    if (err == ESP_ERR_WIFI_STATE || err == ESP_ERR_WIFI_CONN) {
        vTaskDelay(pdMS_TO_TICKS(200));
        err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    }
    memset(wc.sta.password, 0, sizeof(wc.sta.password));
    s_user_disconnected = false;
    return err == ESP_OK ? esp_wifi_connect() : err;
}

/* Asking for a network by name tells everybody nearby which one it is. So listen first. */
static esp_err_t find_saved(uint8_t channel) {
    /* Routers call about every 100 ms. One channel gets the time for several calls. */
    const wifi_scan_config_t sc = { .channel = channel, .show_hidden = true, .scan_type = WIFI_SCAN_TYPE_PASSIVE,
                                    .scan_time.passive = channel != 0U ? 320 : 120 };
    s_find_ch = channel;
    s_finding = true;
    esp_err_t err = esp_wifi_scan_start(&sc, false);
    if (err != ESP_OK) s_finding = false;
    return err;
}

/* Waits 2, 4, 8, 16, then 30 s. Never gives up, because a router can be away for a long time. */
static void schedule_retry(void) {
    if (s_user_disconnected || !s_retry_timer) return;
    uint64_t delay_ms = (s_retry_cnt < 4U) ? (2000ULL << s_retry_cnt) : 30000ULL;
    /* Each try moves the radio to other channels, which disturbs hotspot users. */
    if (s_ap_active && delay_ms < 60000ULL && s_retry_cnt >= 4U) delay_ms = 60000ULL;
    if (s_retry_cnt < UINT8_MAX) s_retry_cnt++;
    esp_timer_stop(s_retry_timer);
    esp_timer_start_once(s_retry_timer, delay_ms * 1000ULL);
}

static void retry_timer_cb(void *arg) {
    (void)arg;
    if (s_user_disconnected || !s_status.initialized) return;
    /* A failed start sends no event, so plan the next try here. */
    if (s_status.scanning || s_finding || rlp_cfg_get()->saved_net_count == 0U || find_saved(s_last_ch) != ESP_OK) schedule_retry();
}

static void net_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    if (!s_lock) return;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.connected = false;
        s_status.ip[0] = s_status.gateway[0] = s_status.dns[0] = '\0';
        s_status.rssi = 0;
        xSemaphoreGive(s_lock);
        if (!s_user_disconnected) {
            if (s_retry_cnt < 4U || s_retry_cnt % 10U == 0U) {
                rlp_log_event(RLP_LOG_WARN, "net", "Wi-Fi not joined (reason %u), trying again",
                              (unsigned)((wifi_event_sta_disconnected_t *)data)->reason);
            }
            schedule_retry();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        const bool finding = s_finding;
        s_finding = false;
        uint16_t num = finding ? FIND_MAX : RLP_MAX_WIFI_SCAN;
        /* Heap-allocate to keep sys_evt task stack safe (wifi_ap_record_t is large in IDF 5.x). */
        wifi_ap_record_t *recs = (wifi_ap_record_t *)calloc(num, sizeof(wifi_ap_record_t));
        esp_err_t err = recs ? esp_wifi_scan_get_ap_records(&num, recs) : ESP_ERR_NO_MEM;
        size_t found = 0;
        if (finding) {
            const rlp_config_t *cfg = rlp_cfg_get();
            int best = -1;
            bool hidden = false;
            uint8_t channel = 0;
            for (uint16_t i = 0; err == ESP_OK && i < num; ++i) {
                if (recs[i].ssid[0] == '\0') hidden = true;
                for (int n = 0; n < (int)cfg->saved_net_count; ++n) {
                    if (n > best && strcmp(cfg->saved_nets[n].ssid, (const char *)recs[i].ssid) == 0) {
                        best = n;
                        channel = recs[i].primary;
                    }
                }
            }
            free(recs);
            if (s_user_disconnected || s_status.connected) return;
            if (best < 0 && s_find_ch != 0U) { /* Not where it was: look everywhere */
                if (find_saved(0) != ESP_OK) schedule_retry();
                return;
            }
            /* A network without a name is near: it may be the saved one, and only asking helps. */
            if (best < 0 && hidden && cfg->saved_net_count > 0U) best = (int)cfg->saved_net_count - 1;
            if (best < 0 || join(cfg->saved_nets[best].ssid, cfg->saved_nets[best].password, channel) != ESP_OK) schedule_retry();
            return;
        }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.scanning = false;
        s_ap_count = 0;
        if (err == ESP_OK) {
            s_status.last_error[0] = '\0';
            for (uint16_t i = 0; i < num && s_ap_count < RLP_MAX_WIFI_SCAN; ++i) {
                if (recs[i].ssid[0] == '\0') continue;
                bool dup = false;
                for (size_t j = 0; j < s_ap_count; ++j) {
                    if (strcmp(s_aps[j].ssid, (const char *)recs[i].ssid) == 0) {
                        if (recs[i].rssi > s_aps[j].rssi) s_aps[j].rssi = recs[i].rssi;
                        dup = true;
                        break;
                    }
                }
                if (!dup) {
                    snprintf(s_aps[s_ap_count].ssid, sizeof(s_aps[s_ap_count].ssid), "%s", (const char *)recs[i].ssid);
                    s_aps[s_ap_count].rssi = recs[i].rssi;
                    s_aps[s_ap_count].channel = recs[i].primary;
                    s_aps[s_ap_count].open = (recs[i].authmode == WIFI_AUTH_OPEN);
                    s_ap_count++;
                }
            }
            found = s_ap_count;
        } else {
            snprintf(s_status.last_error, sizeof(s_status.last_error), "%s", esp_err_to_name(err));
        }
        xSemaphoreGive(s_lock);
        free(recs);
        if (err == ESP_OK) {
            rlp_log_event(RLP_LOG_INFO, "net", "Wi-Fi scan done: %u networks", (unsigned)found);
        } else {
            rlp_log_event(RLP_LOG_ERR, "net", "Wi-Fi scan read fail: %s", esp_err_to_name(err));
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        esp_netif_dns_info_t dns = {0};
        esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns);
        wifi_ap_record_t ap = {0};
        esp_wifi_sta_get_ap_info(&ap);

        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.connected = true;
        s_retry_cnt = 0;
        snprintf(s_status.ssid, sizeof(s_status.ssid), "%.32s", (const char *)ap.ssid);
        snprintf(s_status.ip, sizeof(s_status.ip), IPSTR, IP2STR(&ev->ip_info.ip));
        snprintf(s_status.gateway, sizeof(s_status.gateway), IPSTR, IP2STR(&ev->ip_info.gw));
        snprintf(s_status.dns, sizeof(s_status.dns), IPSTR, IP2STR(&dns.ip.u_addr.ip4));
        s_status.rssi = ap.rssi;
        s_status.last_error[0] = '\0';
        xSemaphoreGive(s_lock);
        if (ap.primary != 0U && ap.primary != s_last_ch) {
            nvs_handle_t h = 0;
            s_last_ch = ap.primary;
            if (nvs_open(SEC_NS, NVS_READWRITE, &h) == ESP_OK) {
                nvs_set_u8(h, "wifi_ch", s_last_ch);
                nvs_commit(h);
                nvs_close(h);
            }
        }
        rlp_http_ensure_sntp(0); /* Clock, if it is switched on */
        /* The log is stored and can be exported: no names or addresses in it. */
        rlp_log_event(RLP_LOG_INFO, "net", "Wi-Fi connected");
    }
}

/* Runs in esp_restart(), before ESP-IDF stops Wi-Fi. A router that does not hear the sign-off keeps
 * the old connection for some seconds and turns the board away (reason 203). */
static void sign_off(void) {
    s_user_disconnected = true; /* Do not join again */
    if (!s_status.connected || esp_wifi_disconnect() != ESP_OK) return;
    for (int i = 0; i < 30 && s_status.connected; ++i) vTaskDelay(pdMS_TO_TICKS(10));
    vTaskDelay(pdMS_TO_TICKS(50)); /* The message must leave the radio */
}

esp_err_t rlp_net_init(void) {
    if (!rlp_vault_net_ok()) return ESP_ERR_INVALID_STATE;
    if (s_status.initialized) return ESP_OK;
    memset(&s_status, 0, sizeof(s_status));
    s_lock = xSemaphoreCreateMutex();
    nvs_handle_t h = 0;
    if (nvs_open(SEC_NS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, "wifi_ch", &s_last_ch) != ESP_OK || s_last_ch > 13U) s_last_ch = 0;
        nvs_close(h);
    }

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;

    s_sta_netif = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(s_sta_netif, ""); /* Tell the router no name */
    const esp_timer_create_args_t rt = { .callback = retry_timer_cb, .name = "wf_retry" };
    esp_timer_create(&rt, &s_retry_timer);
    /* Remove any legacy Wi-Fi driver NVS credentials left before RAM-only mode. */
    nvs_iterator_t it = NULL;
    if (nvs_entry_find(NVS_DEFAULT_PART_NAME, "nvs.net80211", NVS_TYPE_ANY, &it) == ESP_OK) {
        nvs_release_iterator(it);
        nvs_handle_t nh = 0;
        if (nvs_open("nvs.net80211", NVS_READWRITE, &nh) == ESP_OK) {
            if (nvs_erase_all(nh) == ESP_OK && nvs_commit(nh) == ESP_OK) {
                rlp_log_event(RLP_LOG_INFO, "net", "Erased legacy nvs.net80211 credentials");
            }
            nvs_close(nh);
        }
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable = 0; /* The driver must not keep its own copy of the password */
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        rlp_log_event(RLP_LOG_ERR, "net", "esp_wifi_init fail: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) {
        rlp_log_event(RLP_LOG_WARN, "net", "esp_wifi_set_storage(RAM) fail: %s", esp_err_to_name(err));
    }

    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, net_event_handler, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, net_event_handler, NULL);

    set_ap_mac();
    /* Most often the last saved network is joined next: no change is needed then. */
    const rlp_config_t *conf = rlp_cfg_get();
    set_sta_mac(conf->saved_net_count > 0U ? conf->saved_nets[conf->saved_net_count - 1U].ssid : NULL);
    /* Modem sleep switches the radio many times a second. The supply dips make the backlight flicker. */
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_start();
    s_status.initialized = true;
    /* The last one registered runs first. */
    esp_register_shutdown_handler(sign_off);
    rlp_log_event(RLP_LOG_INFO, "net", "Wi-Fi STA initialized (offline until joined)");
    return ESP_OK;
}

esp_err_t rlp_net_stop(void) {
    if (!s_status.initialized) return ESP_OK;
    s_user_disconnected = true;
    rlp_vpn_down();
    if (s_retry_timer) esp_timer_stop(s_retry_timer);
    esp_wifi_scan_stop();
    esp_wifi_disconnect();
    esp_err_t err = esp_wifi_stop();
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.connected = false;
        s_status.scanning = false;
        s_status.ip[0] = s_status.gateway[0] = s_status.dns[0] = '\0';
        s_status.rssi = 0;
        xSemaphoreGive(s_lock);
    }
    rlp_log_event(RLP_LOG_INFO, "net", "Wi-Fi stopped (%s)", esp_err_to_name(err));
    return err;
}

void rlp_net_start_services(void) {
    if (rlp_net_init() != ESP_OK) return;
    rlp_net_try_auto_connect();
    if (rlp_pref_get(RLP_PREF_HOTSPOT)) rlp_net_hotspot_start();
}

void rlp_net_shutdown(void) {
    if (!s_status.initialized) return;
    rlp_net_stop();
    /* The driver keeps the passwords until it is removed. */
    wifi_config_t none = {0};
    esp_wifi_set_config(WIFI_IF_STA, &none);
    esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, net_event_handler);
    esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, net_event_handler);
    const esp_err_t err = esp_wifi_deinit();
    if (err != ESP_OK) rlp_log_event(RLP_LOG_WARN, "net", "Wi-Fi not removed: %s", esp_err_to_name(err));
}

void rlp_net_forget_secrets(void) {
    mbedtls_platform_zeroize(s_ap_pass, sizeof(s_ap_pass));
    mbedtls_platform_zeroize(s_ap_ssid, sizeof(s_ap_ssid));
}

esp_err_t rlp_net_start_scan(void) {
    if (!s_status.initialized || !s_lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_status.scanning) {
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }
    s_status.scanning = true;
    xSemaphoreGive(s_lock);
    if (s_finding) { /* One is running already: show its result, and look for saved networks later */
        s_finding = false;
        schedule_retry();
        return ESP_OK;
    }

    wifi_scan_config_t sc = { .show_hidden = false };
    esp_err_t err = esp_wifi_scan_start(&sc, false);
    if (err == ESP_ERR_WIFI_STATE || err == ESP_ERR_WIFI_CONN) {
        /* STA was mid-connect; stop pending reconnect briefly and retry scan once cleanly. */
        bool was_off = s_user_disconnected;
        s_user_disconnected = true;
        esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(150));
        err = esp_wifi_scan_start(&sc, false);
        s_user_disconnected = was_off;
        schedule_retry(); /* Join again after the scan */
    }
    if (err != ESP_OK) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.scanning = false;
        if (err == ESP_ERR_WIFI_CONN || err == ESP_ERR_WIFI_STATE) {
            snprintf(s_status.last_error, sizeof(s_status.last_error), "Busy connecting");
        } else {
            snprintf(s_status.last_error, sizeof(s_status.last_error), "%s", esp_err_to_name(err));
        }
        xSemaphoreGive(s_lock);
        rlp_log_event(RLP_LOG_WARN, "net", "esp_wifi_scan_start fail: %s", esp_err_to_name(err));
    } else {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.last_error[0] = '\0';
        xSemaphoreGive(s_lock);
    }
    return err;
}

bool rlp_net_is_scanning(void) {
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool v = s_status.scanning;
    xSemaphoreGive(s_lock);
    return v;
}

size_t rlp_net_get_scan_results(rlp_wifi_ap_t *out, size_t max_out) {
    if (!out || max_out == 0 || !s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t n = (s_ap_count < max_out) ? s_ap_count : max_out;
    memcpy(out, s_aps, n * sizeof(rlp_wifi_ap_t));
    xSemaphoreGive(s_lock);
    return n;
}

esp_err_t rlp_net_connect(const char *ssid, const char *password, bool save_cred) {
    if (!s_status.initialized || !s_lock || !ssid || ssid[0] == '\0') return ESP_ERR_INVALID_ARG;

    /* Suppress auto-reconnect while tearing down any active scan or prior association. */
    s_user_disconnected = true;
    if (s_retry_timer) esp_timer_stop(s_retry_timer);
    s_retry_cnt = 0;
    s_finding = false;
    esp_wifi_scan_stop();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.scanning = false;
    xSemaphoreGive(s_lock);

    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(150));

    esp_err_t err = join(ssid, password, 0);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_status.ssid, sizeof(s_status.ssid), "%s", ssid);
    if (err == ESP_OK) {
        s_status.last_error[0] = '\0';
    } else {
        if (err == ESP_ERR_WIFI_CONN) {
            snprintf(s_status.last_error, sizeof(s_status.last_error), "Connecting...");
        } else {
            snprintf(s_status.last_error, sizeof(s_status.last_error), "%s", esp_err_to_name(err));
        }
        rlp_log_event(RLP_LOG_WARN, "net", "Wi-Fi connect fail: %s", esp_err_to_name(err));
    }
    xSemaphoreGive(s_lock);

    if (save_cred) {
        rlp_cfg_upsert_wifi(rlp_cfg_get(), ssid, password);
        rlp_cfg_save();
    }
    return err;
}

esp_err_t rlp_net_disconnect(void) {
    if (!s_status.initialized || !s_lock) return ESP_ERR_INVALID_STATE;
    s_user_disconnected = true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.last_error[0] = '\0';
    xSemaphoreGive(s_lock);
    return esp_wifi_disconnect();
}

esp_err_t rlp_net_try_auto_connect(void) {
    const rlp_config_t *cfg = rlp_cfg_get();
    if (cfg->saved_net_count == 0) return ESP_ERR_NOT_FOUND;
    if (!s_status.initialized) return ESP_ERR_INVALID_STATE;
    rlp_log_event(RLP_LOG_INFO, "net", "Looking for a saved Wi-Fi network");
    s_user_disconnected = false;
    esp_err_t err = find_saved(s_last_ch);
    if (err != ESP_OK) schedule_retry();
    return err;
}

void rlp_net_get_status(rlp_net_status_t *out) {
    if (!out) return;
    if (!s_lock) {
        memset(out, 0, sizeof(*out));
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_lock);
}

bool rlp_net_is_connected(void) {
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool c = s_status.connected;
    xSemaphoreGive(s_lock);
    return c;
}

/* ---- hotspot ---- */
static void random_text(char *out, size_t n) {
    static const char kAlpha[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnpqrstuvwxyz23456789";
    for (size_t i = 0; i < n; ++i) {
        uint32_t r;
        rlp_vault_fill_random(&r, sizeof(r));
        out[i] = kAlpha[r % (sizeof(kAlpha) - 1U)];
    }
    out[n] = '\0';
}

static esp_err_t ap_store(const rlp_ap_cfg_t *c) {
    if (rlp_vault_on()) {
        rlp_secret_ap_t a = {0};
        strlcpy(a.name, c->name, sizeof(a.name));
        strlcpy(a.pass, c->pass, sizeof(a.pass));
        const esp_err_t ve = rlp_vault_set(RLP_SECRET_AP, &a, sizeof(a));
        mbedtls_platform_zeroize(&a, sizeof(a));
        if (ve != ESP_OK) return ve;
    }
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(SEC_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    if (!rlp_vault_on()) {
        err = nvs_set_str(h, "ap_name", c->name);
        if (err == ESP_OK) err = nvs_set_str(h, "ap_pass", c->pass);
    }
    if (err == ESP_OK) err = nvs_set_u8(h, "ap_hide", c->hidden ? 1U : 0U);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

/* The default name ends in random letters, not in a part of the hardware address. */
static void default_name(char out[33]) {
    char r[5];
    random_text(r, 4);
    snprintf(out, 33, "%s-%s", RLP_BRAND_NAME, r);
}

void rlp_net_hotspot_cfg(rlp_ap_cfg_t *out) {
    memset(out, 0, sizeof(*out));
    nvs_handle_t h = 0;
    if (nvs_open(SEC_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(out->name);
        if (nvs_get_str(h, "ap_name", out->name, &n) != ESP_OK) out->name[0] = '\0';
        n = sizeof(out->pass);
        if (nvs_get_str(h, "ap_pass", out->pass, &n) != ESP_OK) out->pass[0] = '\0';
        uint8_t hide = 0;
        out->hidden = nvs_get_u8(h, "ap_hide", &hide) == ESP_OK && hide == 1U;
        nvs_close(h);
    }
    if (rlp_vault_on()) {
        rlp_secret_ap_t a = {0};
        size_t len = sizeof(a);
        out->name[0] = out->pass[0] = '\0';
        const esp_err_t err = rlp_vault_get(RLP_SECRET_AP, &a, &len);
        if (err == ESP_OK && len == sizeof(a)) {
            strlcpy(out->name, a.name, sizeof(out->name));
            strlcpy(out->pass, a.pass, sizeof(out->pass));
        }
        mbedtls_platform_zeroize(&a, sizeof(a));
        /* Locked, or not readable just now: a new password must not replace the stored one. */
        if (err != ESP_OK && err != ESP_ERR_NOT_FOUND && err != ESP_ERR_INVALID_CRC) return;
    }
    const bool ok = rlp_netl_name_ok(out->name) && rlp_netl_pass_ok(out->pass);
    if (!rlp_netl_name_ok(out->name)) default_name(out->name);
    if (!rlp_netl_pass_ok(out->pass)) random_text(out->pass, 10);
    if (!ok) ap_store(out);
}

static void ap_restart_cb(void *arg) {
    (void)arg;
    if (!s_ap_active) return;
    rlp_net_hotspot_stop();
    rlp_net_hotspot_start();
}

esp_err_t rlp_net_hotspot_set(const char *name, const char *pass, int hidden) {
    if (rlp_vault_locked()) return ESP_ERR_INVALID_STATE;
    rlp_ap_cfg_t c;
    rlp_net_hotspot_cfg(&c);
    if (name && name[0] == '\0') default_name(c.name);
    else if (name && rlp_netl_name_ok(name)) snprintf(c.name, sizeof(c.name), "%s", name);
    else if (name) return ESP_ERR_INVALID_ARG;
    if (pass && pass[0] == '\0') random_text(c.pass, 10);
    else if (pass && rlp_netl_pass_ok(pass)) snprintf(c.pass, sizeof(c.pass), "%s", pass);
    else if (pass) return ESP_ERR_INVALID_ARG;
    if (hidden >= 0) c.hidden = hidden != 0;
    esp_err_t err = ap_store(&c);
    if (err == ESP_OK) rlp_vault_scrub_later();
    if (err != ESP_OK || !s_ap_active) return err;
    if (!s_ap_timer) {
        const esp_timer_create_args_t t = { .callback = ap_restart_cb, .name = "ap_new" };
        esp_timer_create(&t, &s_ap_timer);
    }
    esp_timer_stop(s_ap_timer);
    return esp_timer_start_once(s_ap_timer, 1500000ULL); /* The web page still gets its answer */
}

esp_err_t rlp_net_hotspot_start(void) {
    if (!rlp_vault_net_ok()) return ESP_ERR_INVALID_STATE;
    if (!s_status.initialized) {
        esp_err_t ie = rlp_net_init();
        if (ie != ESP_OK) return ie;
    }
    if (s_ap_active) {
        rlp_web_start();
        return ESP_OK;
    }
    if (!s_ap_netif) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
        if (!s_ap_netif) return ESP_FAIL;
        /* Home networks often use 192.168.4.x, the ESP-IDF default. Two equal nets would clash. */
        esp_netif_ip_info_t own = {0};
        own.ip.addr = own.gw.addr = ESP_IP4TOADDR(10, 47, 24, 1);
        own.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
        esp_netif_dhcps_stop(s_ap_netif);
        esp_err_t ne = esp_netif_set_ip_info(s_ap_netif, &own);
        if (ne == ESP_OK) ne = esp_netif_dhcps_start(s_ap_netif);
        if (ne != ESP_OK) rlp_log_event(RLP_LOG_WARN, "net", "Hotspot address: %s", esp_err_to_name(ne));
    }

    rlp_ap_cfg_t set;
    rlp_net_hotspot_cfg(&set);
    if (!rlp_netl_pass_ok(set.pass)) return ESP_ERR_INVALID_STATE;

    wifi_config_t ap = {0};
    ap.ap.ssid_len = (uint8_t)strlen(set.name);
    memcpy(ap.ap.ssid, set.name, ap.ap.ssid_len);
    memcpy(ap.ap.password, set.pass, strlen(set.pass));
    ap.ap.ssid_hidden = set.hidden ? 1U : 0U;
    ap.ap.channel = 1;
    ap.ap.max_connection = 2;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;

    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &ap);
    if (err == ESP_OK) err = esp_wifi_start();
    if (err != ESP_OK) {
        rlp_log_event(RLP_LOG_ERR, "net", "Hotspot start fail: %s", esp_err_to_name(err));
        return err;
    }

    esp_netif_ip_info_t ip = {0};
    char ip_str[16] = "10.47.24.1";
    if (esp_netif_get_ip_info(s_ap_netif, &ip) == ESP_OK && ip.ip.addr != 0) {
        snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&ip.ip));
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_ap_active = true;
    memcpy(s_ap_ssid, set.name, sizeof(s_ap_ssid));
    memcpy(s_ap_pass, set.pass, sizeof(s_ap_pass));
    memcpy(s_ap_ip, ip_str, sizeof(s_ap_ip));
    xSemaphoreGive(s_lock);

    rlp_log_event(RLP_LOG_INFO, "net", "Hotspot is on");
    rlp_web_start();
    return ESP_OK;
}

void rlp_net_hotspot_stop(void) {
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool was = s_ap_active;
    s_ap_active = false;
    s_ap_ssid[0] = s_ap_pass[0] = s_ap_ip[0] = '\0';
    xSemaphoreGive(s_lock);
    if (was && s_status.initialized) {
        esp_wifi_set_mode(WIFI_MODE_STA);
        rlp_log_event(RLP_LOG_INFO, "net", "Hotspot stopped");
        if (!rlp_net_is_connected()) rlp_web_stop();
    }
}

void rlp_net_privacy_changed(void) {
    if (!s_status.initialized) return;
    const bool ap = s_ap_active;
    if (ap) rlp_net_hotspot_stop();
    s_retry_cnt = 0;
    esp_wifi_stop(); /* A joined network is left, and joined again with the new address */
    set_ap_mac();
    esp_wifi_start();
    if (ap) rlp_net_hotspot_start();
}

bool rlp_net_hotspot_info(char ssid[33], char pass[RLP_AP_PASS_MAX + 1], char ip[16]) {
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool on = s_ap_active;
    if (on) {
        if (ssid) memcpy(ssid, s_ap_ssid, 33);
        if (pass) memcpy(pass, s_ap_pass, sizeof(s_ap_pass));
        if (ip) memcpy(ip, s_ap_ip, 16);
    }
    xSemaphoreGive(s_lock);
    return on;
}
