#pragma once
/* Saved data of the installed app: its SPIFFS, LittleFS or FAT partitions. Runs in the background. */
#include <stdbool.h>
#include <stdint.h>
#include "app_manager/app_space_logic.h"
#include "esp_err.h"

typedef struct { bool busy; uint8_t pct; char msg[64]; esp_err_t last_err; } rlp_data_status_t;

/* Files: /sdcard/overseer/data/<app name>-<label>.bin, and with the vault on <app name>-<label>.<key>.bin.enc,
 * encrypted. <key> is the sign of the key (card_file.h), so copies made with another key stay as they are and can be
 * loaded again after its code is entered. They need the open vault: ESP_ERR_INVALID_STATE while it is locked. */
esp_err_t rlp_data_start_backup(void);
esp_err_t rlp_data_start_restore(void);
bool      rlp_data_has_backup(void);
esp_err_t rlp_data_start_clear(void); /* All data and settings of the app */
/* Change the app's data partition: subtype 0 removes it. Erases the data, keeps the app. */
esp_err_t rlp_data_start_resize(uint8_t subtype, uint32_t size);
void      rlp_data_get_status(rlp_data_status_t *out);
