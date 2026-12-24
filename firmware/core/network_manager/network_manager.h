#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define RLP_MAX_WIFI_SCAN 20
#define RLP_AP_PASS_MAX   63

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
/* Wi-Fi, the saved networks and the hotspot, as at the start. Does nothing while the vault is locked. */
void      rlp_net_start_services(void);
/* For good, until the next start: the driver gives its memory back. */
void      rlp_net_shutdown(void);
void      rlp_net_forget_secrets(void);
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
/* The hotspot that is on. False: it is off. */
bool      rlp_net_hotspot_info(char ssid[33], char pass[RLP_AP_PASS_MAX + 1], char ip[16]);

/* Saved hotspot settings. Makes random ones at the first use. */
typedef struct {
    char name[33];
    char pass[RLP_AP_PASS_MAX + 1];
    bool hidden; /* The name is not sent out. Devices must type it */
} rlp_ap_cfg_t;
void      rlp_net_hotspot_cfg(rlp_ap_cfg_t *out);
/* name, pass: NULL keeps the old one, "" makes a new random one. hidden: 0, 1, or -1 to keep.
 * ESP_ERR_INVALID_ARG: name not 1 to 32 bytes or with control characters, password not 8 to 63
 * ASCII characters. A running hotspot starts again 1.5 s later: its users have to join again. */
esp_err_t rlp_net_hotspot_set(const char *name, const char *pass, int hidden);
/* Call after RLP_PREF_PRIVATE_MAC has changed. Joins again with the other address. */
void      rlp_net_privacy_changed(void);
