#pragma once
/*
 * Encrypted files on the SD card: <name>.enc
 *
 * 24 bytes head:  "OSF1", 4 bytes that name the key, 16 random bytes (salt)
 * then blocks:    up to 4096 bytes encrypted with AES-256-GCM, and their 16 byte tag
 *
 * Each file has a key of its own: HMAC-SHA256(file key, "OverSeer card file" + salt). The nonce is the
 * number of the block and a mark on the last one, and the head is checked with every block. So blocks
 * cannot be changed, moved, left out or cut off unseen. scripts/open_files.py reads the same format.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define RLP_CF_KEY_LEN  16U
#define RLP_CF_SALT_LEN 16U
#define RLP_CF_BLOCK    4096U
#define RLP_CF_END      ".enc"
#define RLP_CF_CODE_LEN 35U /* 7 groups of 4 and the lines between them, ends with a zero */

typedef struct rlp_cfile rlp_cfile_t;

bool     rlp_cf_is_name(const char *name);
/* The sign of the key in the head of its files, as 8 letters and digits. It says nothing about the key itself. */
#define RLP_CF_ID_TEXT 9U
bool     rlp_cf_id_text(const uint8_t key[RLP_CF_KEY_LEN], char out[RLP_CF_ID_TEXT]);
/* Size of the encrypted file. */
uint32_t rlp_cf_sealed_size(uint32_t plain);

/* key NULL: the file is not encrypted. With key every block but the last has RLP_CF_BLOCK bytes, the last
 * one is written also when it is empty, and buf holds something else afterwards. */
esp_err_t rlp_cf_create(const char *path, const uint8_t *key, const uint8_t salt[RLP_CF_SALT_LEN], rlp_cfile_t **out);
/* Right after creating a file without key: gives it its full size. If the power fails while it is written, the
 * card still knows where all of it is, so it can be overwritten later. */
esp_err_t rlp_cf_reserve(rlp_cfile_t *f, uint32_t size);
esp_err_t rlp_cf_write(rlp_cfile_t *f, uint8_t *buf, size_t n, bool last);

/* ESP_ERR_NOT_FOUND: cannot be opened. ESP_ERR_NOT_SUPPORTED: not such a file.
 * ESP_ERR_INVALID_STATE: made with another key. ESP_ERR_INVALID_SIZE: cut off. */
esp_err_t rlp_cf_open(const char *path, const uint8_t *key, rlp_cfile_t **out, uint32_t *plain_size);
/* The next block. *n is 0 at the end. ESP_ERR_INVALID_CRC: damaged or changed. */
esp_err_t rlp_cf_read(rlp_cfile_t *f, uint8_t buf[RLP_CF_BLOCK], size_t *n);
/* ESP_FAIL: the last bytes did not reach the card. */
esp_err_t rlp_cf_close(rlp_cfile_t *f);

/* The key as text to write down. Reading allows small letters, spaces, O for 0, and I or L for 1. */
void rlp_cf_code(const uint8_t key[RLP_CF_KEY_LEN], char out[RLP_CF_CODE_LEN]);
bool rlp_cf_code_read(const char *text, uint8_t key[RLP_CF_KEY_LEN]);
