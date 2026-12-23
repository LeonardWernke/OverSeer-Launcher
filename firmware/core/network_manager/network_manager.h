#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define RLP_MAX_WIFI_SCAN 20

typedef struct {
    char    ssid[33];
    int8_t  rssi;
    uint8_t channel;
    bool    open;
} rlp_wifi_ap_t;

typedef struct {
    bool    initialized;
    bool    connected;
    bool    scanning;
    char    ssid[33];
    char    ip[16];
    char    gateway[16];
    char    dns[16];
    int8_t  rssi;
    char    last_error[48];
} rlp_net_status_t;

esp_err_t rlp_net_init(void);
esp_err_t rlp_net_stop(void);
esp_err_t rlp_net_start_scan(void);
bool      rlp_net_is_scanning(void);
size_t    rlp_net_get_scan_results(rlp_wifi_ap_t *out, size_t max_out);
esp_err_t rlp_net_connect(const char *ssid, const char *password, bool save_cred);
esp_err_t rlp_net_disconnect(void);
esp_err_t rlp_net_try_auto_connect(void);
void      rlp_net_get_status(rlp_net_status_t *out);
bool      rlp_net_is_connected(void);

esp_err_t rlp_net_hotspot_start(void);
void      rlp_net_hotspot_stop(void);
bool      rlp_net_hotspot_info(char ssid[33], char pass[16], char ip[16]);
