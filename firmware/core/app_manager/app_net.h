#pragma once
/* The screen of a finished app over its own Wi-Fi: puts the module of app_net/ into an app that was just
 * written to flash. app_net_logic.h describes how it finds its place. */
#include "app_manager/app_net_logic.h"
#include "esp_err.h"
#include "esp_partition.h"

#define RLP_NET_PORT 8089 /* As in app_net/module.c */

/* room_at, room_addr: from the installer (app_fix_logic.h). ESP_ERR_NOT_SUPPORTED: the module does not fit
 * this app, and nothing was changed. Any other error: the image is damaged now. */
esp_err_t rlp_net_add(const esp_partition_t *part, uint32_t app_len, uint32_t room_at, uint32_t room_addr);
/* The key for the installed app. False: it has no module. */
bool rlp_net_installed_key(char key[NET_KEY_LEN + 1U]);
