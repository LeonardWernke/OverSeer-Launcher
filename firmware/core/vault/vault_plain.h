#pragma once
/* The places where the secrets are while the vault is off. Used to move them in and out. */
#include <stdbool.h>
#include "vault/vault.h"

/* As stored in the vault. ESP_ERR_NOT_FOUND: there is none. */
esp_err_t rlp_plain_read(rlp_secret_t id, void *out, size_t *len);
esp_err_t rlp_plain_write(rlp_secret_t id, const void *data, size_t len);
/* Something in plaintext is left. Settings that are not secret do not count. */
bool      rlp_plain_present(void);
/* Removes all of it and keeps the settings that are not secret. Can be repeated. */
esp_err_t rlp_plain_purge(void);
