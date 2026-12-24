#pragma once
/* Parts of the vault that need no board: a suggested passphrase, and which launchers know the vault. */
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#define RLP_VAULT_SUGGEST_WORDS 6U /* 62 bits */
/* Random words with spaces between them. out needs 6 * 6 bytes. */
esp_err_t rlp_vault_suggest(char *out, size_t cap);

/* A launcher that knows the vault holds this text. Feed the image in pieces of any size, *at starts
 * at 0. True once the text was found. */
bool rlp_vault_mark_feed(size_t *at, const void *data, size_t len);
