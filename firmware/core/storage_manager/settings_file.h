#pragma once
/*
 * All settings of OverSeer in one encrypted file on the SD card: networks, passwords, lock, vault and keys.
 * The format of the file is that of card_file.h. Inside: "OSB1", and then each entry of the settings area.
 *
 * Not in it: what belongs to the board or to the installed app, and the time of the dead man's switch.
 * After a restore that time starts again, so an old backup cannot erase the board.
 */
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "vault/card_file.h"

#ifndef RLP_SF_PATH /* The test sets other ones */
#define RLP_SF_DIR  "/sdcard/overseer"
#define RLP_SF_PATH RLP_SF_DIR "/settings.bak"
#endif

bool      rlp_sf_there(void);
/* Replaces an older one after the new one was read back. */
esp_err_t rlp_sf_save(const uint8_t key[RLP_CF_KEY_LEN]);
/* ESP_ERR_INVALID_STATE: made with another key. ESP_ERR_INVALID_CRC: damaged or changed.
 * ESP_ERR_INVALID_VERSION: from a newer OverSeer. */
esp_err_t rlp_sf_check(const uint8_t key[RLP_CF_KEY_LEN]);
/* Replaces all settings. Nothing else may write settings meanwhile, and the caller must restart afterwards, also
 * after an error: then the old settings are back. */
esp_err_t rlp_sf_restore(const uint8_t key[RLP_CF_KEY_LEN]);
/* At the start, before the settings are read: after a power cut in a restore they are neither old nor new. They
 * are removed then, and this returns true. The file on the card is still there. */
bool      rlp_sf_clean_cut(void);
