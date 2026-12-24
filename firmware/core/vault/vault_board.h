#pragma once
/* The vault on the board: start, long jobs, cleaning RAM and flash. */
#include "vault/vault.h"

/* First call in app_main(): takes true random numbers while neither Wi-Fi nor the ADC is in use. */
void rlp_vault_seed(void);
/* Right after nvs_flash_init() and before the files are mounted. */
void rlp_vault_boot(void);

/* False while the vault is locked, a vault job runs, or the board is about to start an app.
 * Wi-Fi, the hotspot and the web server must stay off then. */
bool rlp_vault_net_ok(void);

typedef enum { RLP_VJOB_NONE = 0, RLP_VJOB_UNLOCK, RLP_VJOB_ON, RLP_VJOB_CHANGE, RLP_VJOB_OFF } rlp_vault_job_t;
typedef struct {
    rlp_vault_job_t job;
    esp_err_t       err;    /* See vault.h. ESP_ERR_NOT_FINISHED: another job uses the flash */
    uint32_t        copies; /* RLP_VJOB_ON: copies of secrets inside the installed app or its data */
} rlp_vault_result_t;
/* Runs in a task of its own. The passphrases are copied, and overwritten afterwards. b: the new one. */
esp_err_t rlp_vault_job_start(rlp_vault_job_t job, const char *a, const char *b);
bool      rlp_vault_job_busy(void);
/* True once when a job has ended. */
bool      rlp_vault_job_take(rlp_vault_result_t *out);

/* In place of esp_restart() before an app starts. With the vault on: stops web and Wi-Fi, overwrites
 * the secrets and all free memory, then restarts. It returns at once, and the restart follows. */
void rlp_vault_restart(void);
bool rlp_vault_leaving(void);
/* The UI task has cleaned its own memory. */
void rlp_vault_ui_clean(void);

/* An older launcher cannot read the vault, and saves new secrets unencrypted. Its image in this slot must
 * not start while the vault is on, unless the owner has agreed at the board: ESP_ERR_INVALID_VERSION. */
esp_err_t rlp_vault_check_launcher(const void *partition, uint32_t size);
void      rlp_vault_allow_old(bool yes); /* For one start. Take it back if that fails */
bool      rlp_vault_old_allowed(void);

/* Settings of apps on the SD card, saved by "Save data". They are not encrypted. */
uint32_t rlp_vault_card_backups(void);
/* Overwrites and deletes them. Returns how many are left. */
uint32_t rlp_vault_card_delete(void);
