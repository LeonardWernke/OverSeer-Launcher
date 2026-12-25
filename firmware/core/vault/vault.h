#pragma once
/*
 * Optional vault for saved secrets. Off by default.
 *
 * A random 256-bit data key encrypts each secret with AES-256-GCM. The data key is stored encrypted
 * with a key made from the passphrase by PBKDF2-HMAC-SHA256. All cryptography comes from mbedTLS.
 *
 * On:       the secrets are in the vault only, never as plaintext.
 * Locked:   on, and nobody has entered the passphrase since the start. Reading and writing fail with
 *           ESP_ERR_INVALID_STATE. Callers must not fall back to plaintext or to new values.
 *
 * Only the screen may turn it on, open it, change it or turn it off.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "configuration_manager/config_logic.h"
#include "esp_err.h"

#define RLP_VAULT_NVS_NS     "seer_vault"
#define RLP_VAULT_SEED_LEN   96U      /* For rlp_vault_rng_seed(). vault.c checks that mbedTLS needs no more */
#define RLP_VAULT_ROUNDS_MIN 20000U   /* Never fewer, however slow the board is */
#define RLP_VAULT_ROUNDS_MAX 4000000U
#define RLP_VAULT_KDF_MS     1000U    /* One try should take about this long */
#define RLP_VAULT_PASS_MIN   16U
#define RLP_VAULT_PASS_MAX   96U
#define RLP_SECRET_MAX       400U     /* Largest secret in bytes */

typedef enum {
    RLP_SECRET_NETS = 0, /* rlp_secret_nets_t */
    RLP_SECRET_AP,       /* rlp_secret_ap_t */
    RLP_SECRET_PAT,      /* GitHub token, RLP_SECRET_PAT_LEN bytes, ends with zeros */
    RLP_SECRET_PIN,      /* Web PIN, RLP_SECRET_PIN_LEN bytes, ends with zeros */
    RLP_SECRET_MAC,      /* 16 bytes */
    RLP_SECRET_TLS,      /* Private key of the web server, DER */
    RLP_SECRET_VPN,      /* rlp_vpn_cfg_t */
    RLP_SECRET_RELAY,    /* rlp_relay_cfg_t */
    RLP_SECRET_COUNT,
    RLP_SECRET_FILES = RLP_SECRET_COUNT, /* 16 bytes, for files on the card. Only in the vault, never plaintext */
} rlp_secret_t;

typedef struct {
    uint8_t         count;
    rlp_wifi_cred_t nets[RLP_MAX_SAVED_NETS];
} rlp_secret_nets_t;

typedef struct {
    char name[33];
    char pass[64];
} rlp_secret_ap_t;

#define RLP_SECRET_PAT_LEN 128U
#define RLP_SECRET_PIN_LEN 13U
#define RLP_SECRET_MAC_LEN 16U

bool rlp_vault_on(void);
bool rlp_vault_locked(void);

/* *len: size of the buffer in, size of the secret out.
 * ESP_ERR_NOT_FOUND: nothing stored. ESP_ERR_INVALID_STATE: locked or off.
 * ESP_ERR_INVALID_CRC: the record is damaged, changed or belongs to another secret. */
esp_err_t rlp_vault_get(rlp_secret_t id, void *out, size_t *len);
/* Writes only when the value is new. */
esp_err_t rlp_vault_set(rlp_secret_t id, const void *data, size_t len);
esp_err_t rlp_vault_del(rlp_secret_t id);

/* The key for encrypted files on the card, see card_file.h. create: makes one if there is none yet.
 * ESP_ERR_NOT_FOUND: none yet. Turning the vault off deletes it. Then only its code on paper opens the files. */
esp_err_t rlp_vault_file_key(uint8_t out[16], bool create);

/* At least 16 characters, not only digits, and not a few characters again and again. */
bool rlp_vault_pass_ok(const char *pass);

/* All of these take a second or longer and need 5 KB of stack: call them from a task of their own.
 *   ESP_ERR_INVALID_ARG    the passphrase cannot be right, or is too weak for a new one
 *   ESP_ERR_INVALID_CRC    wrong passphrase
 *   ESP_ERR_INVALID_STATE  wait after 5 wrong tries, see rlp_vault_wait_s(), or already on
 *   ESP_ERR_NOT_FOUND      the vault is off */
esp_err_t rlp_vault_unlock(const char *pass);
/* Copies all secrets into the vault, checks them, then switches over. The plaintext is erased at the
 * next start, so the caller must restart the board after ESP_OK. */
esp_err_t rlp_vault_turn_on(const char *pass, uint32_t rounds);
/* Encrypts only the data key again. Restart after ESP_OK: it erases the old copy of the data key. */
esp_err_t rlp_vault_change(const char *old_pass, const char *new_pass, uint32_t rounds);
/* Writes the secrets back as plaintext. */
esp_err_t rlp_vault_turn_off(const char *pass);
/* Seconds to wait after too many wrong tries. */
uint32_t  rlp_vault_wait_s(void);
/* Rounds of the key derivation that take about RLP_VAULT_KDF_MS here. */
uint32_t  rlp_vault_measure_rounds(void);

/* Random bytes from a generator that is seeded with the radio off, too. */
esp_err_t rlp_vault_rng_seed(const uint8_t *seed, size_t len);
esp_err_t rlp_vault_random(void *out, size_t len);
/* For keys and passwords outside the vault: esp_fill_random() alone is weak while Wi-Fi is off. */
void rlp_vault_fill_random(void *out, size_t len);
/* A secret was deleted or replaced: the next start overwrites what is left of it, also with the vault off. */
void rlp_vault_scrub_later(void);

/* Overwrites the data key in RAM. The vault is locked then. */
void rlp_vault_forget(void);

/* First thing after NVS is ready: finishes or undoes what a power cut stopped, and removes plaintext
 * while the vault is on. *scrub: erased entries may still hold secrets, so overwrite them now and then
 * call rlp_vault_scrub_done(). */
esp_err_t rlp_vault_load(bool *scrub);
esp_err_t rlp_vault_scrub_done(void);
