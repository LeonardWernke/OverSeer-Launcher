#include "vault/card_file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"
#include "storage_manager/fast_read.h"

#define TAG_LEN   16U
#define ID_LEN    4U
#define HEAD_LEN  (4U + ID_LEN + RLP_CF_SALT_LEN)
#define FULL      (RLP_CF_BLOCK + TAG_LEN)
#define NONCE_LEN 12U

struct rlp_cfile {
    FILE               *f;
    bool                sealed, writing, ended;
    uint32_t            block;
    uint32_t            left; /* Bytes that are still to be read, without tags */
    uint8_t             head[HEAD_LEN];
    mbedtls_gcm_context gcm;
};

static const uint8_t k_magic[4] = { 'O', 'S', 'F', '1' };

bool rlp_cf_is_name(const char *name) {
    const size_t n = strlen(name), e = sizeof(RLP_CF_END) - 1U;
    return n > e && strcasecmp(name + n - e, RLP_CF_END) == 0;
}

uint32_t rlp_cf_sealed_size(uint32_t plain) {
    const uint32_t blocks = plain == 0U ? 1U : (plain - 1U) / RLP_CF_BLOCK + 1U;
    return HEAD_LEN + plain + blocks * TAG_LEN;
}

/* ---- keys ---- */
static bool mac(const uint8_t key[RLP_CF_KEY_LEN], const char *what, const uint8_t *more, size_t len, uint8_t out[32]) {
    uint8_t in[48];
    const size_t n = strlen(what);
    memcpy(in, what, n);
    if (len > 0U) memcpy(in + n, more, len);
    return mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, RLP_CF_KEY_LEN, in, n + len, out) == 0;
}

static bool key_id(const uint8_t key[RLP_CF_KEY_LEN], uint8_t out[ID_LEN]) {
    uint8_t m[32];
    const bool ok = mac(key, "OverSeer card key", NULL, 0, m);
    memcpy(out, m, ID_LEN);
    return ok;
}

bool rlp_cf_id_text(const uint8_t key[RLP_CF_KEY_LEN], char out[RLP_CF_ID_TEXT]) {
    uint8_t id[ID_LEN];
    if (!key_id(key, id)) return false;
    snprintf(out, RLP_CF_ID_TEXT, "%02x%02x%02x%02x", id[0], id[1], id[2], id[3]);
    return true;
}

/* The head is complete. */
static esp_err_t start(rlp_cfile_t *f, const uint8_t key[RLP_CF_KEY_LEN]) {
    uint8_t own[32];
    const bool ok = mac(key, "OverSeer card file", f->head + 4U + ID_LEN, RLP_CF_SALT_LEN, own) &&
                    mbedtls_gcm_setkey(&f->gcm, MBEDTLS_CIPHER_ID_AES, own, 256) == 0;
    mbedtls_platform_zeroize(own, sizeof(own));
    return ok ? ESP_OK : ESP_FAIL;
}

static void nonce_of(const rlp_cfile_t *f, bool last, uint8_t out[NONCE_LEN]) {
    memset(out, 0, NONCE_LEN);
    for (int i = 0; i < 4; ++i) out[7 + i] = (uint8_t)(f->block >> (24 - 8 * i));
    out[11] = last ? 1U : 0U;
}

static rlp_cfile_t *new_file(bool sealed, bool writing) {
    rlp_cfile_t *f = calloc(1, sizeof(*f));
    if (!f) return NULL;
    f->sealed = sealed;
    f->writing = writing;
    mbedtls_gcm_init(&f->gcm);
    return f;
}

esp_err_t rlp_cf_close(rlp_cfile_t *f) {
    if (!f) return ESP_OK;
    const bool ok = !f->f || fclose(f->f) == 0 || !f->writing;
    mbedtls_gcm_free(&f->gcm);
    mbedtls_platform_zeroize(f, sizeof(*f));
    free(f);
    return ok ? ESP_OK : ESP_FAIL;
}

/* ---- writing ---- */
esp_err_t rlp_cf_create(const char *path, const uint8_t *key, const uint8_t salt[RLP_CF_SALT_LEN], rlp_cfile_t **out) {
    *out = NULL;
    rlp_cfile_t *f = new_file(key != NULL, true);
    if (!f) return ESP_ERR_NO_MEM;
    esp_err_t err = ESP_OK;
    if (key) {
        memcpy(f->head, k_magic, sizeof(k_magic));
        memcpy(f->head + 4U + ID_LEN, salt, RLP_CF_SALT_LEN);
        err = key_id(key, f->head + 4U) ? start(f, key) : ESP_FAIL;
    }
    if (err == ESP_OK) {
        f->f = fopen(path, "wb");
        if (!f->f || (key && fwrite(f->head, 1, HEAD_LEN, f->f) != HEAD_LEN)) err = ESP_FAIL;
    }
    if (err != ESP_OK) rlp_cf_close(f);
    else *out = f;
    return err;
}

esp_err_t rlp_cf_reserve(rlp_cfile_t *f, uint32_t size) {
    if (f->sealed || !f->writing) return ESP_ERR_INVALID_ARG;
    const int fd = fileno(f->f);
    return lseek(fd, (off_t)size, SEEK_SET) == (off_t)size && fsync(fd) == 0 && lseek(fd, 0, SEEK_SET) == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t rlp_cf_write(rlp_cfile_t *f, uint8_t *buf, size_t n, bool last) {
    if (!f->sealed) return fwrite(buf, 1, n, f->f) == n ? ESP_OK : ESP_FAIL;
    if (f->ended || n > RLP_CF_BLOCK || (!last && n != RLP_CF_BLOCK)) return ESP_ERR_INVALID_ARG;
    uint8_t nonce[NONCE_LEN], tag[TAG_LEN];
    nonce_of(f, last, nonce);
    if (mbedtls_gcm_crypt_and_tag(&f->gcm, MBEDTLS_GCM_ENCRYPT, n, nonce, NONCE_LEN, f->head, HEAD_LEN, buf, buf,
                                  TAG_LEN, tag) != 0) return ESP_FAIL;
    f->block++;
    f->ended = last;
    return fwrite(buf, 1, n, f->f) == n && fwrite(tag, 1, TAG_LEN, f->f) == TAG_LEN ? ESP_OK : ESP_FAIL;
}

/* ---- reading ---- */
esp_err_t rlp_cf_open(const char *path, const uint8_t *key, rlp_cfile_t **out, uint32_t *plain_size) {
    *out = NULL;
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size < 0) return ESP_ERR_NOT_FOUND;
    uint32_t size = (uint32_t)st.st_size;
    rlp_cfile_t *f = new_file(key != NULL, false);
    if (!f) return ESP_ERR_NO_MEM;
    f->f = rlp_open_fast(path);
    esp_err_t err = f->f ? ESP_OK : ESP_ERR_NOT_FOUND;
    if (err == ESP_OK && key) {
        uint8_t id[ID_LEN];
        if (fread(f->head, 1, HEAD_LEN, f->f) != HEAD_LEN || memcmp(f->head, k_magic, sizeof(k_magic)) != 0) {
            err = ESP_ERR_NOT_SUPPORTED;
        } else if (!key_id(key, id)) {
            err = ESP_FAIL;
        } else if (memcmp(id, f->head + 4U, ID_LEN) != 0) {
            err = ESP_ERR_INVALID_STATE;
        } else {
            const uint32_t body = size - HEAD_LEN, blocks = (body + FULL - 1U) / FULL;
            size = body - blocks * TAG_LEN;
            /* Every other length is not one that writing can give. */
            err = body < TAG_LEN || rlp_cf_sealed_size(size) != body + HEAD_LEN ? ESP_ERR_INVALID_SIZE : start(f, key);
        }
    }
    if (err != ESP_OK) {
        rlp_cf_close(f);
        return err;
    }
    f->left = size;
    *plain_size = size;
    *out = f;
    return ESP_OK;
}

esp_err_t rlp_cf_read(rlp_cfile_t *f, uint8_t buf[RLP_CF_BLOCK], size_t *n) {
    *n = 0;
    if (f->ended) return ESP_OK;
    const size_t want = f->left < RLP_CF_BLOCK ? f->left : RLP_CF_BLOCK;
    const bool last = f->left <= RLP_CF_BLOCK;
    if (fread(buf, 1, want, f->f) != want) return ESP_FAIL;
    if (f->sealed) {
        uint8_t nonce[NONCE_LEN], tag[TAG_LEN];
        if (fread(tag, 1, TAG_LEN, f->f) != TAG_LEN) return ESP_FAIL;
        nonce_of(f, last, nonce);
        if (mbedtls_gcm_auth_decrypt(&f->gcm, want, nonce, NONCE_LEN, f->head, HEAD_LEN, tag, TAG_LEN, buf, buf) != 0) {
            mbedtls_platform_zeroize(buf, RLP_CF_BLOCK);
            return ESP_ERR_INVALID_CRC;
        }
    }
    f->block++;
    f->left -= (uint32_t)want;
    f->ended = last;
    *n = want;
    return ESP_OK;
}

/* ---- the code on paper ---- */
/* 128 bits of the key and 12 bits to find typing errors, as 28 signs of 5 bits. */
static const char k_signs[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
#define SIGNS 28U

static uint16_t check_of(const uint8_t key[RLP_CF_KEY_LEN]) {
    uint8_t m[32];
    mac(key, "OverSeer card code", NULL, 0, m);
    return (uint16_t)((m[0] << 4) | (m[1] >> 4));
}

void rlp_cf_code(const uint8_t key[RLP_CF_KEY_LEN], char out[RLP_CF_CODE_LEN]) {
    uint8_t b[18] = {0};
    memcpy(b, key, RLP_CF_KEY_LEN);
    const uint16_t c = check_of(key);
    b[16] = (uint8_t)(c >> 4);
    b[17] = (uint8_t)(c << 4);
    size_t w = 0;
    for (size_t i = 0; i < SIGNS; ++i) {
        if (i > 0U && i % 4U == 0U) out[w++] = '-';
        const size_t at = i * 5U;
        const unsigned two = ((unsigned)b[at / 8U] << 8) | (at / 8U + 1U < sizeof(b) ? b[at / 8U + 1U] : 0U);
        out[w++] = k_signs[(two >> (11U - at % 8U)) & 31U];
    }
    out[w] = '\0';
    mbedtls_platform_zeroize(b, sizeof(b));
}

bool rlp_cf_code_read(const char *text, uint8_t key[RLP_CF_KEY_LEN]) {
    uint8_t b[18] = {0};
    size_t n = 0;
    bool ok = true;
    for (; *text && ok; ++text) {
        char c = *text;
        if (c == ' ' || c == '-') continue;
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (c == 'O') c = '0';
        if (c == 'I' || c == 'L') c = '1';
        const char *s = strchr(k_signs, c);
        ok = s != NULL && n < SIGNS;
        if (!ok) break;
        const unsigned v = (unsigned)(s - k_signs);
        for (unsigned i = 0; i < 5U; ++i) {
            const size_t at = n * 5U + i;
            if (v & (16U >> i)) b[at / 8U] |= (uint8_t)(0x80U >> (at % 8U));
        }
        n++;
    }
    ok = ok && n == SIGNS && check_of(b) == (uint16_t)((b[16] << 4) | (b[17] >> 4));
    if (ok) memcpy(key, b, RLP_CF_KEY_LEN);
    mbedtls_platform_zeroize(b, sizeof(b));
    return ok;
}
