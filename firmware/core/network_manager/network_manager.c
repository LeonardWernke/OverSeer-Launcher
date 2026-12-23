#include "network_manager/network_manager.h"
#include "network_manager/http_stream.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "configuration_manager/configuration_manager.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "logging_manager/logging_manager.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "rlp_brand.h"
#include "web_ui/web_server.h"

static SemaphoreHandle_t s_lock = NULL;
static rlp_net_status_t  s_status;
static rlp_wifi_ap_t     s_aps[RLP_MAX_WIFI_SCAN];
static size_t            s_ap_count = 0;
static esp_netif_t      *s_sta_netif = NULL;
static esp_netif_t      *s_ap_netif = NULL;
static bool              s_ap_active = false;
static char              s_ap_ssid[33];
static char              s_ap_pass[16];
static char              s_ap_ip[16];
static bool              s_user_disconnected = false;
static uint8_t           s_retry_cnt = 0;
static esp_timer_handle_t s_retry_timer = NULL;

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
    if (s_status.scanning || esp_wifi_connect() != ESP_OK) schedule_retry();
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
        uint16_t num = RLP_MAX_WIFI_SCAN;
        /* Heap-allocate to keep sys_evt task stack safe (wifi_ap_record_t is large in IDF 5.x). */
        wifi_ap_record_t *recs = (wifi_ap_record_t *)calloc(RLP_MAX_WIFI_SCAN, sizeof(wifi_ap_record_t));
        esp_err_t err = recs ? esp_wifi_scan_get_ap_records(&num, recs) : ESP_ERR_NO_MEM;
        size_t found = 0;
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

        char ssid_copy[33], ip_copy[16];
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.connected = true;
        s_retry_cnt = 0;
        snprintf(s_status.ssid, sizeof(s_status.ssid), "%s", (const char *)ap.ssid);
        snprintf(s_status.ip, sizeof(s_status.ip), IPSTR, IP2STR(&ev->ip_info.ip));
        snprintf(s_status.gateway, sizeof(s_status.gateway), IPSTR, IP2STR(&ev->ip_info.gw));
        snprintf(s_status.dns, sizeof(s_status.dns), IPSTR, IP2STR(&dns.ip.u_addr.ip4));
        s_status.rssi = ap.rssi;
        s_status.last_error[0] = '\0';
        snprintf(ssid_copy, sizeof(ssid_copy), "%s", s_status.ssid);
        snprintf(ip_copy, sizeof(ip_copy), "%s", s_status.ip);
        xSemaphoreGive(s_lock);
        rlp_http_ensure_sntp(0); /* Clock */
        rlp_log_event(RLP_LOG_INFO, "net", "Connected: %s IP=%s", ssid_copy, ip_copy);
    }
}

esp_err_t rlp_net_init(void) {
    if (s_status.initialized) return ESP_OK;
    memset(&s_status, 0, sizeof(s_status));
    s_lock = xSemaphoreCreateMutex();

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;

    s_sta_netif = esp_netif_create_default_wifi_sta();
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

    esp_wifi_set_mode(WIFI_MODE_STA);
    /* Modem sleep switches the radio many times a second. The supply dips make the backlight flicker. */
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_start();
    s_status.initialized = true;
    rlp_log_event(RLP_LOG_INFO, "net", "Wi-Fi STA initialized (offline until joined)");
    return ESP_OK;
}

esp_err_t rlp_net_stop(void) {
    if (!s_status.initialized) return ESP_OK;
    s_user_disconnected = true;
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

esp_err_t rlp_net_start_scan(void) {
    if (!s_status.initialized || !s_lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_status.scanning) {
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }
    s_status.scanning = true;
    xSemaphoreGive(s_lock);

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
    esp_wifi_scan_stop();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.scanning = false;
    xSemaphoreGive(s_lock);

    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(150));

    wifi_config_t wc = {0};
    snprintf((char *)wc.sta.ssid, sizeof(wc.sta.ssid), "%s", ssid);
    if (password) {
        snprintf((char *)wc.sta.password, sizeof(wc.sta.password), "%s", password);
    }
    wc.sta.threshold.authmode = (password && password[0]) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    if (err == ESP_ERR_WIFI_STATE || err == ESP_ERR_WIFI_CONN) {
        vTaskDelay(pdMS_TO_TICKS(200));
        err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    }
    s_user_disconnected = false;
    if (err == ESP_OK) {
        err = esp_wifi_connect();
    }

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
    const rlp_wifi_cred_t *last = &cfg->saved_nets[cfg->saved_net_count - 1];
    rlp_log_event(RLP_LOG_INFO, "net", "Auto-connecting saved Wi-Fi: %s", last->ssid);
    return rlp_net_connect(last->ssid, last->password, false);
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

static esp_err_t load_or_gen_ap_pass(char out[16]) {
    static const char kAlpha[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnpqrstuvwxyz23456789";
    nvs_handle_t h = 0;
    if (nvs_open("rlp_sec", NVS_READONLY, &h) == ESP_OK) {
        size_t sz = 16;
        esp_err_t err = nvs_get_str(h, "ap_pass", out, &sz);
        nvs_close(h);
        if (err == ESP_OK && strlen(out) == 10) return ESP_OK;
    }
    for (int i = 0; i < 10; ++i) {
        out[i] = kAlpha[esp_random() % (sizeof(kAlpha) - 1U)];
    }
    out[10] = '\0';
    if (nvs_open("rlp_sec", NVS_READWRITE, &h) == ESP_OK) {
        esp_err_t err = nvs_set_str(h, "ap_pass", out);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
        return err;
    }
    return ESP_OK;
}

esp_err_t rlp_net_hotspot_start(void) {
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

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    char ssid[33];
    char pass[16];
    snprintf(ssid, sizeof(ssid), "%s-%02X%02X", RLP_BRAND_NAME, mac[4], mac[5]);
    load_or_gen_ap_pass(pass);

    wifi_config_t ap = {0};
    snprintf((char *)ap.ap.ssid, sizeof(ap.ap.ssid), "%.31s", ssid);
    ap.ap.ssid_len = (uint8_t)strlen(ssid);
    snprintf((char *)ap.ap.password, sizeof(ap.ap.password), "%.15s", pass);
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
    memcpy(s_ap_ssid, ssid, sizeof(s_ap_ssid));
    memcpy(s_ap_pass, pass, sizeof(s_ap_pass));
    memcpy(s_ap_ip, ip_str, sizeof(s_ap_ip));
    xSemaphoreGive(s_lock);

    rlp_log_event(RLP_LOG_INFO, "net", "Hotspot active: %s IP=%s", ssid, ip_str);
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

bool rlp_net_hotspot_info(char ssid[33], char pass[16], char ip[16]) {
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool on = s_ap_active;
    if (on) {
        if (ssid) memcpy(ssid, s_ap_ssid, 33);
        if (pass) memcpy(pass, s_ap_pass, 16);
        if (ip) memcpy(ip, s_ap_ip, 16);
    }
    xSemaphoreGive(s_lock);
    return on;
}
