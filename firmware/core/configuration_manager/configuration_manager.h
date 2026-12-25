#pragma once
#include "configuration_manager/config_logic.h"
#include "esp_err.h"

esp_err_t rlp_cfg_load(void);
esp_err_t rlp_cfg_save(void);
esp_err_t rlp_cfg_save_scrubbed(void); /* Also replaces the previous copy: use after removing a password */
esp_err_t rlp_cfg_reset_defaults(void);
#define RLP_WEB_PIN_MAX 12U /* The web PIN has 6 to 12 digits */

esp_err_t rlp_cfg_backup_to_storage(void);
/* Backups of older versions hold Wi-Fi passwords. Called at each start. */
void      rlp_cfg_clean_old_backup(void);
esp_err_t rlp_cfg_restore_from_storage(void);
rlp_config_t *rlp_cfg_get(void);
bool rlp_cfg_loaded_cleanly(void);
/* The passphrase was right: takes the saved networks from the vault. UI task only. */
void rlp_cfg_vault_opened(void);
/* Overwrites the networks in RAM, just before a restart. */
void rlp_cfg_forget_secrets(void);

/* Isolated secure credential storage (never logged/backed up/exported!) */
esp_err_t rlp_sec_set_github_token(const char *token);
bool      rlp_sec_has_github_token(void);
bool      rlp_sec_get_github_token(char *out_buf, size_t out_len);
esp_err_t rlp_sec_clear_github_token(void);

esp_err_t rlp_sec_set_web_pin(const char *pin);
bool      rlp_sec_has_custom_web_pin(void);
bool      rlp_sec_get_web_pin(char *out_buf, size_t out_len);
esp_err_t rlp_sec_clear_web_pin(void);

/* Settings of the tunnel, with its private key. data NULL: remove. */
esp_err_t rlp_sec_set_vpn(const void *data, size_t len);
bool      rlp_sec_get_vpn(void *out, size_t len);
esp_err_t rlp_sec_set_relay(const void *data, size_t len); /* The same with a rlp_relay_cfg_t */
bool      rlp_sec_get_relay(void *out, size_t len);
/* Wrong web PINs in a row. Kept over a restart, so that a restart does not end the waiting time. */
uint8_t   rlp_sec_get_pin_fails(void);
void      rlp_sec_set_pin_fails(uint8_t n);

esp_err_t rlp_sec_set_allow_unsigned_apps(bool allow);
bool      rlp_sec_get_allow_unsigned_apps(void);
esp_err_t rlp_sec_clear_allow_unsigned_apps(void);

esp_err_t rlp_sec_set_last_app_name(const char *name);
bool      rlp_sec_get_last_app_name(char *out_buf, size_t out_len);
esp_err_t rlp_sec_clear_last_app_name(void);
