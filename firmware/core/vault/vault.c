#include "vault/vault.h"

#include <stdlib.h>
#include <string.h>
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/constant_time.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "vault/vault_plain.h"

#define KEY_STATE "state"
#define KEY_HEAD  "head"
#define KEY_BAD   "bad"
#define KEY_SCRUB "scrub"

/* No state: off. The other steps can only be seen after a power cut. */
#define ST_IN  1U /* Moving in: the plaintext still counts */
#define ST_ON  2U
#define ST_OUT 3U /* Moving out: the vault still counts */

#define NONCE_LEN 12U
#define TAG_LEN   16U
#define KEY_LEN   32U
#define REC_VER   1U
#define MAX_BAD   5U
#define LOCK_S    60U
#define LOCK_MAX_S 3600U

typedef struct __attribute__((packed)) {
    uint8_t  magic[4];
    uint32_t rounds;
    uint8_t  salt[16];
    uint8_t  nonce[NONCE_LEN];
    uint8_t  tag[TAG_LEN];
    uint8_t  key[KEY_LEN]; /* The data key, encrypted */
} head_t;

typedef struct __attribute__((packed)) {
    uint8_t ver;
    uint8_t nonce[NONCE_LEN];
    uint8_t tag[TAG_LEN];
    uint8_t data[];
} rec_t;

static const uint8_t k_magic[4] = { 'O', 'S', 'V', '1' };
static const char *const k_name[RLP_SECRET_COUNT + 1] = { "nets", "ap", "pat", "pin", "mac", "tls", "vpn", "relay", "files" };

static SemaphoreHandle_t        s_lock;
static volatile bool            s_on;
static volatile bool            s_open;
static uint8_t                  s_key[KEY_LEN];
static uint8_t                  s_bad;
static int64_t                  s_wait_until;
static mbedtls_ctr_drbg_context s_rng;
static bool                     s_rng_ready;

static void take(void) { xSemaphoreTake(s_lock, portMAX_DELAY); }
static void give(void) { xSemaphoreGive(s_lock); }

bool rlp_vault_on(void) { return s_on; }
bool rlp_vault_locked(void) { return s_on && !s_open; }

/* ---- random numbers ---- */
static int seed_cb(void *arg, unsigned char *out, size_t len) {
    const uint8_t **seed = arg;
    if (*seed) { /* The first time */
        memcpy(out, *seed, len);
        *seed += len;
    } else {
        esp_fill_random(out, len); /* Later ones are mixed into the good state */
    }
    return 0;
}

_Static_assert(RLP_VAULT_SEED_LEN >= 2U * MBEDTLS_CTR_DRBG_ENTROPY_LEN, "With SHA-512 mbedTLS wants more than without");

esp_err_t rlp_vault_rng_seed(const uint8_t *seed, size_t len) {
    static const uint8_t *s_seed;
    if (len < 2U * MBEDTLS_CTR_DRBG_ENTROPY_LEN) return ESP_ERR_INVALID_ARG;
    s_seed = seed;
    mbedtls_ctr_drbg_init(&s_rng);
    s_rng_ready = mbedtls_ctr_drbg_seed(&s_rng, seed_cb, &s_seed, (const unsigned char *)"OverSeer vault", 14) == 0;
    s_seed = NULL;
    return s_rng_ready ? ESP_OK : ESP_FAIL;
}

/* Called with the lock taken. */
static esp_err_t random_bytes(void *out, size_t len) {
    if (!s_rng_ready) return ESP_ERR_INVALID_STATE;
    uint8_t more[16];
    esp_fill_random(more, sizeof(more));
    return mbedtls_ctr_drbg_random_with_add(&s_rng, out, len, more, sizeof(more)) == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t rlp_vault_random(void *out, size_t len) {
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    take();
    const esp_err_t err = random_bytes(out, len);
    give();
    return err;
}

void rlp_vault_fill_random(void *out, size_t len) {
    if (rlp_vault_random(out, len) != ESP_OK) esp_fill_random(out, len);
}

/* ---- storage ---- */
static esp_err_t put_blob(const char *key, const void *data, size_t len) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(RLP_VAULT_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, key, data, len);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static esp_err_t get_blob(const char *key, void *out, size_t *len) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(RLP_VAULT_NVS_NS, NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_blob(h, key, out, len);
        nvs_close(h);
    }
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_ERR_NOT_FOUND : err;
}

/* value 0 removes the key. */
static esp_err_t put_num(const char *key, uint8_t value) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(RLP_VAULT_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = value ? nvs_set_u8(h, key, value) : nvs_erase_key(h, key);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static esp_err_t get_num(const char *key, uint8_t *value) {
    *value = 0;
    nvs_handle_t h;
    esp_err_t err = nvs_open(RLP_VAULT_NVS_NS, NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_u8(h, key, value);
        nvs_close(h);
    }
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

/* Records without a state do not count. */
static esp_err_t drop_records(void) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(RLP_VAULT_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    for (int i = -1; i <= RLP_SECRET_FILES && err == ESP_OK; ++i) {
        err = nvs_erase_key(h, i < 0 ? KEY_HEAD : k_name[i]);
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    }
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

/* ---- encryption ---- */
/* Encrypts with a new nonce, or decrypts and checks. In place is allowed. */
static esp_err_t seal(const uint8_t key[KEY_LEN], const void *aad, size_t aad_len, uint8_t nonce[NONCE_LEN],
                      uint8_t tag[TAG_LEN], const uint8_t *in, uint8_t *out, size_t len) {
    esp_err_t err = random_bytes(nonce, NONCE_LEN);
    if (err != ESP_OK) return err;
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    int rc = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, KEY_LEN * 8U);
    if (rc == 0) {
        rc = mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, len, nonce, NONCE_LEN, aad, aad_len, in, out,
                                       TAG_LEN, tag);
    }
    mbedtls_gcm_free(&g);
    return rc == 0 ? ESP_OK : ESP_FAIL;
}

static esp_err_t unseal(const uint8_t key[KEY_LEN], const void *aad, size_t aad_len, const uint8_t nonce[NONCE_LEN],
                        const uint8_t tag[TAG_LEN], const uint8_t *in, uint8_t *out, size_t len) {
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    int rc = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, KEY_LEN * 8U);
    if (rc == 0) rc = mbedtls_gcm_auth_decrypt(&g, len, nonce, NONCE_LEN, aad, aad_len, tag, TAG_LEN, in, out);
    mbedtls_gcm_free(&g);
    if (rc != 0) mbedtls_platform_zeroize(out, len);
    return rc == 0 ? ESP_OK : rc == MBEDTLS_ERR_GCM_AUTH_FAILED ? ESP_ERR_INVALID_CRC : ESP_FAIL;
}

/* The name and the format version are part of the check: records cannot change places. */
static size_t rec_aad(rlp_secret_t id, char out[32]) {
    static const char kPre[] = "OverSeer vault rec ";
    size_t n = sizeof(kPre) - 1U;
    memcpy(out, kPre, n);
    out[n++] = (char)REC_VER;
    const size_t l = strlen(k_name[id]);
    memcpy(out + n, k_name[id], l);
    return n + l;
}

static esp_err_t rec_read(const uint8_t key[KEY_LEN], rlp_secret_t id, void *out, size_t *len) {
    size_t n = 0;
    esp_err_t err = get_blob(k_name[id], NULL, &n);
    if (err != ESP_OK) return err;
    if (n <= sizeof(rec_t) || n > sizeof(rec_t) + RLP_SECRET_MAX) return ESP_ERR_INVALID_CRC;
    const size_t dl = n - sizeof(rec_t);
    if (dl > *len) return ESP_ERR_INVALID_SIZE;
    rec_t *r = malloc(n);
    if (!r) return ESP_ERR_NO_MEM;
    err = get_blob(k_name[id], r, &n);
    if (err == ESP_OK && r->ver != REC_VER) err = ESP_ERR_INVALID_CRC;
    if (err == ESP_OK) {
        char aad[32];
        const size_t al = rec_aad(id, aad);
        err = unseal(key, aad, al, r->nonce, r->tag, r->data, out, dl);
    }
    if (err == ESP_OK) *len = dl;
    free(r);
    return err;
}

static esp_err_t rec_write(const uint8_t key[KEY_LEN], rlp_secret_t id, const void *data, size_t len) {
    if (len == 0U || len > RLP_SECRET_MAX) return ESP_ERR_INVALID_SIZE;
    rec_t *r = malloc(sizeof(*r) + len);
    if (!r) return ESP_ERR_NO_MEM;
    char aad[32];
    const size_t al = rec_aad(id, aad);
    r->ver = REC_VER;
    esp_err_t err = seal(key, aad, al, r->nonce, r->tag, data, r->data, len);
    if (err == ESP_OK) err = put_blob(k_name[id], r, sizeof(*r) + len);
    mbedtls_platform_zeroize(r, sizeof(*r) + len);
    free(r);
    return err;
}

/* True: the record holds exactly this. */
static bool rec_is(const uint8_t key[KEY_LEN], rlp_secret_t id, const void *data, size_t len) {
    uint8_t *b = malloc(RLP_SECRET_MAX);
    if (!b) return false;
    size_t n = RLP_SECRET_MAX;
    const bool same = rec_read(key, id, b, &n) == ESP_OK && n == len && mbedtls_ct_memcmp(b, data, len) == 0;
    mbedtls_platform_zeroize(b, RLP_SECRET_MAX);
    free(b);
    return same;
}

/* ---- passphrase ---- */
static bool derive(const char *pass, const head_t *h, uint8_t out[KEY_LEN]) {
    return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const unsigned char *)pass, strlen(pass), h->salt,
                                         sizeof(h->salt), h->rounds, KEY_LEN, out) == 0;
}

/* Magic, rounds and salt are checked together with the data key. */
#define HEAD_AAD_LEN offsetof(head_t, nonce)

static esp_err_t head_make(head_t *h, const char *pass, uint32_t rounds, const uint8_t key[KEY_LEN]) {
    memcpy(h->magic, k_magic, sizeof(h->magic));
    h->rounds = rounds < RLP_VAULT_ROUNDS_MIN ? RLP_VAULT_ROUNDS_MIN
              : rounds > RLP_VAULT_ROUNDS_MAX ? RLP_VAULT_ROUNDS_MAX : rounds;
    esp_err_t err = random_bytes(h->salt, sizeof(h->salt));
    uint8_t kek[KEY_LEN];
    if (err == ESP_OK && !derive(pass, h, kek)) err = ESP_FAIL;
    if (err == ESP_OK) err = seal(kek, h, HEAD_AAD_LEN, h->nonce, h->tag, key, h->key, KEY_LEN);
    mbedtls_platform_zeroize(kek, sizeof(kek));
    return err;
}

static esp_err_t head_read(head_t *h) {
    size_t n = sizeof(*h);
    esp_err_t err = get_blob(KEY_HEAD, h, &n);
    if (err != ESP_OK) return ESP_FAIL;
    return n == sizeof(*h) && memcmp(h->magic, k_magic, sizeof(k_magic)) == 0 && h->rounds >= RLP_VAULT_ROUNDS_MIN &&
           h->rounds <= RLP_VAULT_ROUNDS_MAX ? ESP_OK : ESP_FAIL;
}

static esp_err_t head_open(const char *pass, uint8_t key[KEY_LEN]) {
    head_t h;
    esp_err_t err = head_read(&h);
    if (err != ESP_OK) return err;
    uint8_t kek[KEY_LEN];
    err = derive(pass, &h, kek) ? unseal(kek, &h, HEAD_AAD_LEN, h.nonce, h.tag, h.key, key, KEY_LEN) : ESP_FAIL;
    mbedtls_platform_zeroize(kek, sizeof(kek));
    return err;
}

bool rlp_vault_pass_ok(const char *pass) {
    if (!pass) return false;
    const size_t n = strlen(pass);
    if (n < RLP_VAULT_PASS_MIN || n > RLP_VAULT_PASS_MAX) return false;
    unsigned letters = 0, kinds = 0;
    for (size_t i = 0; i < n; ++i) {
        const char c = pass[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (unsigned char)c >= 0x80U) letters++;
        if (!memchr(pass, c, i)) kinds++;
    }
    return letters >= 4U && kinds >= 6U;
}

static void wait_after(uint8_t bad) {
    uint32_t s = LOCK_S;
    for (uint8_t i = MAX_BAD; i < bad && s < LOCK_MAX_S; ++i) s *= 2U;
    s_wait_until = esp_timer_get_time() + (int64_t)(s < LOCK_MAX_S ? s : LOCK_MAX_S) * 1000000;
}

uint32_t rlp_vault_wait_s(void) {
    const int64_t left = s_wait_until - esp_timer_get_time();
    return left > 0 ? (uint32_t)((left + 999999) / 1000000) : 0U;
}

/* Called with the lock taken. */
static esp_err_t check(const char *pass, uint8_t key[KEY_LEN]) {
    if (!s_on) return ESP_ERR_NOT_FOUND;
    if (rlp_vault_wait_s() > 0U) return ESP_ERR_INVALID_STATE;
    if (!rlp_vault_pass_ok(pass)) return ESP_ERR_INVALID_ARG;

    /* The try is counted and saved before the check: cutting the power does not give more tries. */
    if (s_bad < UINT8_MAX) s_bad++;
    if (put_num(KEY_BAD, s_bad) != ESP_OK) return ESP_FAIL;
    const esp_err_t err = head_open(pass, key);
    if (err == ESP_ERR_INVALID_CRC) {
        rlp_log_event(RLP_LOG_WARN, "vault", "Wrong passphrase (%u in a row)", (unsigned)s_bad);
        if (s_bad >= MAX_BAD) wait_after(s_bad);
    } else if (err == ESP_OK) {
        s_bad = 0;
        s_wait_until = 0;
        put_num(KEY_BAD, 0);
    }
    return err;
}

esp_err_t rlp_vault_unlock(const char *pass) {
    uint8_t key[KEY_LEN];
    take();
    const esp_err_t err = check(pass, key);
    if (err == ESP_OK) {
        memcpy(s_key, key, sizeof(s_key));
        s_open = true;
    }
    give();
    mbedtls_platform_zeroize(key, sizeof(key));
    if (err == ESP_OK) rlp_log_event(RLP_LOG_INFO, "vault", "Vault is open");
    return err;
}

void rlp_vault_forget(void) {
    if (!s_lock) return;
    take(); /* A record that is being written must not get a key that is half overwritten */
    s_open = false;
    mbedtls_platform_zeroize(s_key, sizeof(s_key));
    if (s_rng_ready) {
        s_rng_ready = false;
        mbedtls_ctr_drbg_free(&s_rng);
    }
    give();
}

uint32_t rlp_vault_measure_rounds(void) {
    const uint32_t kTest = 2000U;
    uint8_t out[KEY_LEN];
    head_t h = { .rounds = kTest };
    const int64_t t = esp_timer_get_time();
    const bool ok = derive("only for the time", &h, out);
    const int64_t us = esp_timer_get_time() - t;
    uint32_t n = RLP_VAULT_ROUNDS_MIN;
    if (ok && us > 0) {
        const uint64_t want = (uint64_t)kTest * RLP_VAULT_KDF_MS * 1000U / (uint64_t)us;
        n = want < RLP_VAULT_ROUNDS_MIN ? RLP_VAULT_ROUNDS_MIN
          : want > RLP_VAULT_ROUNDS_MAX ? RLP_VAULT_ROUNDS_MAX : (uint32_t)want;
    }
    rlp_log_event(RLP_LOG_INFO, "vault", "Key derivation: %lu rounds took %lu ms, using %lu", (unsigned long)kTest,
                  (unsigned long)(us / 1000), (unsigned long)n);
    return n;
}

/* ---- secrets ---- */
esp_err_t rlp_vault_get(rlp_secret_t id, void *out, size_t *len) {
    if (!s_open) return ESP_ERR_INVALID_STATE;
    take();
    const esp_err_t err = s_open ? rec_read(s_key, id, out, len) : ESP_ERR_INVALID_STATE;
    give();
    if (err == ESP_ERR_INVALID_CRC) rlp_log_event(RLP_LOG_ERR, "vault", "Record %s is damaged", k_name[id]);
    return err;
}

esp_err_t rlp_vault_set(rlp_secret_t id, const void *data, size_t len) {
    if (!s_open) return ESP_ERR_INVALID_STATE;
    take();
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (s_open) err = rec_is(s_key, id, data, len) ? ESP_OK : rec_write(s_key, id, data, len);
    give();
    return err;
}

esp_err_t rlp_vault_del(rlp_secret_t id) {
    if (!s_open) return ESP_ERR_INVALID_STATE;
    take();
    const esp_err_t err = s_open ? put_num(k_name[id], 0) : ESP_ERR_INVALID_STATE;
    give();
    return err;
}

esp_err_t rlp_vault_file_key(uint8_t out[16], bool create) {
    if (!s_open) return ESP_ERR_INVALID_STATE;
    take();
    size_t n = 16;
    esp_err_t err = s_open ? rec_read(s_key, RLP_SECRET_FILES, out, &n) : ESP_ERR_INVALID_STATE;
    if (err == ESP_OK && n != 16U) err = ESP_ERR_INVALID_CRC;
    if (err == ESP_ERR_NOT_FOUND && create) {
        err = random_bytes(out, 16);
        if (err == ESP_OK) err = rec_write(s_key, RLP_SECRET_FILES, out, 16);
        /* No file may be encrypted with a key that is not in flash. */
        if (err == ESP_OK && !rec_is(s_key, RLP_SECRET_FILES, out, 16)) err = ESP_FAIL;
    }
    give();
    if (err != ESP_OK) mbedtls_platform_zeroize(out, 16);
    return err;
}

/* ---- on, off, change ---- */
static esp_err_t move_in(const uint8_t key[KEY_LEN], uint8_t *buf) {
    esp_err_t err = ESP_OK;
    for (int i = 0; i < RLP_SECRET_COUNT && err == ESP_OK; ++i) {
        size_t n = RLP_SECRET_MAX;
        err = rlp_plain_read((rlp_secret_t)i, buf, &n);
        if (err == ESP_ERR_NOT_FOUND) {
            err = ESP_OK;
            continue;
        }
        if (err == ESP_OK) err = rec_write(key, (rlp_secret_t)i, buf, n);
        if (err == ESP_OK && !rec_is(key, (rlp_secret_t)i, buf, n)) err = ESP_FAIL;
    }
    return err;
}

esp_err_t rlp_vault_turn_on(const char *pass, uint32_t rounds) {
    if (!rlp_vault_pass_ok(pass)) return ESP_ERR_INVALID_ARG;
    uint8_t *buf = malloc(RLP_SECRET_MAX);
    if (!buf) return ESP_ERR_NO_MEM;
    uint8_t key[KEY_LEN], again[KEY_LEN];
    head_t h;
    take();
    esp_err_t err = s_on ? ESP_ERR_INVALID_STATE : ESP_OK;
    const bool began = err == ESP_OK;
    if (err == ESP_OK) err = put_num(KEY_STATE, ST_IN);
    if (err == ESP_OK) err = drop_records();
    if (err == ESP_OK) err = random_bytes(key, sizeof(key));
    if (err == ESP_OK) err = head_make(&h, pass, rounds, key);
    if (err == ESP_OK) err = put_blob(KEY_HEAD, &h, sizeof(h));
    /* What is in flash now must open with the passphrase. Only then the secrets follow. */
    if (err == ESP_OK) err = head_open(pass, again);
    if (err == ESP_OK && mbedtls_ct_memcmp(key, again, sizeof(key)) != 0) err = ESP_FAIL;
    if (err == ESP_OK) err = move_in(key, buf);
    if (err == ESP_OK) err = put_num(KEY_BAD, 0);
    if (err == ESP_OK) err = put_num(KEY_SCRUB, 1);
    /* From here on the vault counts. The next start removes the plaintext. */
    if (err == ESP_OK) err = put_num(KEY_STATE, ST_ON);
    if (err != ESP_OK && began) {
        /* A failed write of the state may still have reached the flash: only a clear "off" is safe to clean up. */
        if (put_num(KEY_STATE, 0) == ESP_OK) drop_records();
    }
    give();
    mbedtls_platform_zeroize(key, sizeof(key));
    mbedtls_platform_zeroize(again, sizeof(again));
    mbedtls_platform_zeroize(buf, RLP_SECRET_MAX);
    free(buf);
    if (err == ESP_OK) rlp_log_event(RLP_LOG_INFO, "vault", "Turn on: secrets copied and checked");
    else rlp_log_event(RLP_LOG_ERR, "vault", "Turn on: failed, nothing changed (0x%x)", (unsigned)err);
    return err;
}

esp_err_t rlp_vault_change(const char *old_pass, const char *new_pass, uint32_t rounds) {
    if (!rlp_vault_pass_ok(new_pass)) return ESP_ERR_INVALID_ARG;
    uint8_t key[KEY_LEN], again[KEY_LEN];
    head_t was, h;
    take();
    esp_err_t err = check(old_pass, key);
    if (err == ESP_OK) err = head_read(&was);
    if (err == ESP_OK) err = head_make(&h, new_pass, rounds, key);
    if (err == ESP_OK) err = put_num(KEY_SCRUB, 1); /* The old copy opens with the old passphrase */
    if (err == ESP_OK) {
        err = put_blob(KEY_HEAD, &h, sizeof(h));
        if (err == ESP_OK) err = head_open(new_pass, again);
        if (err == ESP_OK && mbedtls_ct_memcmp(key, again, sizeof(key)) != 0) err = ESP_FAIL;
        if (err != ESP_OK) {
            put_blob(KEY_HEAD, &was, sizeof(was));
            err = ESP_FAIL;
        }
    }
    give();
    mbedtls_platform_zeroize(key, sizeof(key));
    mbedtls_platform_zeroize(again, sizeof(again));
    if (err == ESP_OK) rlp_log_event(RLP_LOG_INFO, "vault", "Passphrase changed");
    return err;
}

static esp_err_t move_out(const uint8_t key[KEY_LEN], uint8_t *buf, uint8_t *back) {
    esp_err_t err = ESP_OK;
    for (int i = 0; i < RLP_SECRET_COUNT && err == ESP_OK; ++i) {
        size_t n = RLP_SECRET_MAX, m = RLP_SECRET_MAX;
        err = rec_read(key, (rlp_secret_t)i, buf, &n);
        if (err == ESP_ERR_NOT_FOUND || err == ESP_ERR_INVALID_CRC) { /* Nothing can bring a damaged one back */
            err = ESP_OK;
            continue;
        }
        if (err == ESP_OK) err = rlp_plain_write((rlp_secret_t)i, buf, n);
        if (err == ESP_OK) err = rlp_plain_read((rlp_secret_t)i, back, &m);
        if (err == ESP_OK && (n != m || mbedtls_ct_memcmp(buf, back, n) != 0)) err = ESP_FAIL;
    }
    return err;
}

esp_err_t rlp_vault_turn_off(const char *pass) {
    uint8_t *buf = malloc(2U * RLP_SECRET_MAX);
    if (!buf) return ESP_ERR_NO_MEM;
    uint8_t key[KEY_LEN];
    take();
    esp_err_t err = check(pass, key);
    if (err == ESP_OK) {
        err = put_num(KEY_SCRUB, 1);
        if (err == ESP_OK) err = put_num(KEY_STATE, ST_OUT);
        if (err == ESP_OK) err = move_out(key, buf, buf + RLP_SECRET_MAX);
        if (err == ESP_OK) err = put_num(KEY_STATE, 0);
        if (err == ESP_OK) {
            s_on = false;
            s_open = false;
            mbedtls_platform_zeroize(s_key, sizeof(s_key));
            drop_records();
        } else if (put_num(KEY_STATE, ST_ON) == ESP_OK) {
            rlp_plain_purge();
        }
    }
    give();
    mbedtls_platform_zeroize(key, sizeof(key));
    mbedtls_platform_zeroize(buf, 2U * RLP_SECRET_MAX);
    free(buf);
    if (err == ESP_OK) rlp_log_event(RLP_LOG_WARN, "vault", "Vault is off: secrets are plaintext again");
    return err;
}

/* ---- start ---- */
esp_err_t rlp_vault_load(bool *scrub) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    *scrub = false;
    uint8_t st = 0, sc = 0;
    esp_err_t err = get_num(KEY_STATE, &st);
    if (err != ESP_OK) { /* Not readable is not the same as off */
        s_on = true;
        return err;
    }
    if (st == ST_IN) {
        /* The plaintext is complete. The state goes last, so this repeats after a power cut. */
        err = drop_records();
        if (err == ESP_OK) err = put_num(KEY_STATE, 0);
        rlp_log_event(RLP_LOG_WARN, "vault", "Turning on was interrupted: the vault is off");
        st = 0;
    } else if (st == 0U) {
        size_t n = 0;
        if (get_blob(KEY_HEAD, NULL, &n) == ESP_OK) err = drop_records();
    }
    if (st != 0U) {
        s_on = true;
        get_num(KEY_BAD, &s_bad);
        if (s_bad >= MAX_BAD) wait_after(s_bad);
        /* Also what an older launcher has saved after a rollback. */
        if (rlp_plain_present()) {
            err = put_num(KEY_SCRUB, 1);
            if (err == ESP_OK) err = rlp_plain_purge();
            rlp_log_event(err == ESP_OK ? RLP_LOG_INFO : RLP_LOG_ERR, "vault", "Unencrypted secrets %s",
                          err == ESP_OK ? "removed" : "could not be removed");
        }
        if (err == ESP_OK && st != ST_ON) err = put_num(KEY_STATE, ST_ON);
    }
    if (get_num(KEY_SCRUB, &sc) == ESP_OK) *scrub = err == ESP_OK && sc != 0U;
    return err;
}

void rlp_vault_scrub_later(void) {
    uint8_t sc = 0;
    if (get_num(KEY_SCRUB, &sc) == ESP_OK && sc != 0U) return;
    if (put_num(KEY_SCRUB, 1) != ESP_OK) rlp_log_event(RLP_LOG_WARN, "vault", "Old entries stay in flash for now");
}

esp_err_t rlp_vault_scrub_done(void) { return put_num(KEY_SCRUB, 0); }
