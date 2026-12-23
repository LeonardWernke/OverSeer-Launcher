#include "update_manager/crypto_verify.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/ecp.h"
#include "mbedtls/md.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "update_manager/pem_text.h"

#define RLP_PUBKEY_PATH      "/storage/release_pub.pem"
#define RLP_PUBKEY_BAK_PATH  "/storage/release_pub.bak"
#define RLP_PENDING_KEY_PATH "/storage/pending_pub.pem"
#define RLP_PENDING_TMP_PATH "/storage/pending_pub.tmp"
#define RLP_KEY_NVS_NS       "rlp_keys"
#define RLP_KEY_VER_NVS      "kver"
#define RLP_KEY_REV_NVS      "revoked"
#define RLP_MAX_REVOKED      4

typedef struct {
    char list[RLP_MAX_REVOKED][17];
    uint8_t count;
} rlp_revoked_store_t;

static void bytes_to_hex(const uint8_t *in, size_t len, char *out) {
    static const char kHex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; ++i) {
        out[i * 2]     = kHex[(in[i] >> 4) & 0x0F];
        out[i * 2 + 1] = kHex[in[i] & 0x0F];
    }
    out[len * 2] = '\0';
}

static void log_stack_margin(void) {
    rlp_log_event(RLP_LOG_INFO, "crypto", "Task %s: lowest free stack %u B", pcTaskGetName(NULL),
                  (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static bool file_exists(const char *path, size_t min_sz, size_t max_sz) {
    struct stat st;
    return (stat(path, &st) == 0 && (size_t)st.st_size >= min_sz && (size_t)st.st_size <= max_sz);
}

static bool read_pem_and_fp(const char *path, uint8_t *out_pem, size_t cap,
                            size_t *out_len, char out_fp65[65]) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(out_pem, 1, cap - 1, f);
    fclose(f);
    if (n < 32) return false;
    out_pem[n] = '\0';
    if (out_len) *out_len = n;
    uint8_t digest[32] = {0};
    mbedtls_sha256(out_pem, n, digest, 0);
    bytes_to_hex(digest, 32, out_fp65);
    return true;
}

/* Strictly require an ECDSA P-256 (secp256r1) public key — reject RSA/P-384/malformed. */
static bool validate_ec_p256_pubkey_pem(const uint8_t *pem, size_t len) {
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    int rc = mbedtls_pk_parse_public_key(&pk, pem, len + 1);
    bool ok = false;
    if (rc == 0 && mbedtls_pk_can_do(&pk, MBEDTLS_PK_ECKEY)) {
        const mbedtls_ecp_keypair *ec = mbedtls_pk_ec(pk);
        if (ec && ec->MBEDTLS_PRIVATE(grp).id == MBEDTLS_ECP_DP_SECP256R1) {
            ok = true;
        }
    }
    mbedtls_pk_free(&pk);
    return ok;
}

static void load_revoked(rlp_revoked_store_t *rs) {
    memset(rs, 0, sizeof(*rs));
    nvs_handle_t h = 0;
    if (nvs_open(RLP_KEY_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t sz = sizeof(*rs);
        nvs_get_blob(h, RLP_KEY_REV_NVS, rs, &sz);
        if (rs->count > RLP_MAX_REVOKED) rs->count = 0;
        nvs_close(h);
    }
}

static uint16_t get_key_version(void) {
    uint16_t v = 0;
    nvs_handle_t h = 0;
    if (nvs_open(RLP_KEY_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u16(h, RLP_KEY_VER_NVS, &v);
        nvs_close(h);
    }
    return v;
}

static void bump_key_version(void) {
    uint16_t v = get_key_version() + 1;
    nvs_handle_t h = 0;
    if (nvs_open(RLP_KEY_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u16(h, RLP_KEY_VER_NVS, v);
        nvs_commit(h);
        nvs_close(h);
    }
}

void rlp_crypto_recover_key_files(void) {
    unlink(RLP_PENDING_TMP_PATH);
    if (!file_exists(RLP_PUBKEY_PATH, 32, RLP_PEM_MAX - 1) &&
        file_exists(RLP_PUBKEY_BAK_PATH, 32, RLP_PEM_MAX - 1)) {
        if (rename(RLP_PUBKEY_BAK_PATH, RLP_PUBKEY_PATH) == 0) {
            rlp_log_event(RLP_LOG_WARN, "crypto", "Recovered release_pub.pem from release_pub.bak");
        }
    }
}

bool rlp_crypto_has_pubkey(void) {
#ifdef RLP_ROOT_PUBKEY_PEM
    return true;
#else
    return file_exists(RLP_PUBKEY_PATH, 32, RLP_PEM_MAX - 1);
#endif
}

bool rlp_crypto_is_key_revoked(const char *fp_prefix) {
    if (!fp_prefix || fp_prefix[0] == '\0') return false;
    rlp_revoked_store_t rs;
    load_revoked(&rs);
    for (uint8_t i = 0; i < rs.count; ++i) {
        if (strncmp(rs.list[i], fp_prefix, 16) == 0) return true;
    }
    return false;
}

esp_err_t rlp_crypto_revoke_key(const char *fp_prefix) {
    if (!fp_prefix || strlen(fp_prefix) < 16) return ESP_ERR_INVALID_ARG;
    rlp_revoked_store_t rs;
    load_revoked(&rs);
    for (uint8_t i = 0; i < rs.count; ++i) {
        if (strncmp(rs.list[i], fp_prefix, 16) == 0) return ESP_OK;
    }
    uint8_t idx = (rs.count < RLP_MAX_REVOKED) ? rs.count++ : (RLP_MAX_REVOKED - 1);
    snprintf(rs.list[idx], sizeof(rs.list[idx]), "%.16s", fp_prefix);
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_KEY_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, RLP_KEY_REV_NVS, &rs, sizeof(rs));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    rlp_log_event(RLP_LOG_WARN, "crypto", "REVOKED signing key %.16s", fp_prefix);
    return err;
}

esp_err_t rlp_crypto_remove_key(void) {
    rlp_key_info_t ki;
    rlp_crypto_get_key_info(&ki);
    if (!ki.provisioned) return ESP_ERR_NOT_FOUND;
    /* Refused first: a power loss in between leaves a key that no longer counts. */
    esp_err_t err = rlp_crypto_revoke_key(ki.fingerprint);
    if (err != ESP_OK) return err;
    unlink(RLP_PUBKEY_BAK_PATH);
    return unlink(RLP_PUBKEY_PATH) == 0 ? ESP_OK : ESP_FAIL;
}

void rlp_crypto_get_key_info(rlp_key_info_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    snprintf(out->alg, sizeof(out->alg), "ECDSA-P256-SHA256");
    out->key_version = get_key_version();

    uint8_t pem[RLP_PEM_MAX];
    size_t len = 0;
    if (file_exists(RLP_PUBKEY_PATH, 32, RLP_PEM_MAX - 1) &&
        read_pem_and_fp(RLP_PUBKEY_PATH, pem, sizeof(pem), &len, out->fingerprint)) {
        out->provisioned = true;
        snprintf(out->key_id, sizeof(out->key_id), "%.16s", out->fingerprint);
        out->revoked = rlp_crypto_is_key_revoked(out->key_id);
    }
    char pfp[65] = {0};
    if (file_exists(RLP_PENDING_KEY_PATH, 32, RLP_PEM_MAX - 1) &&
        read_pem_and_fp(RLP_PENDING_KEY_PATH, pem, sizeof(pem), &len, pfp)) {
        out->pending_approval = true;
        snprintf(out->pending_fp, sizeof(out->pending_fp), "%.16s", pfp);
    }
}

esp_err_t rlp_crypto_stage_pending_pubkey(const char *pem, size_t len, char *out_fp_prefix, size_t out_len) {
    if (!pem || len < 32 || !strstr(pem, "BEGIN PUBLIC KEY")) return ESP_ERR_INVALID_ARG;
    uint8_t buf[RLP_PEM_MAX];
    if (!rlp_pem_normalize(pem, len, buf, sizeof(buf), &len)) return ESP_ERR_INVALID_ARG;
    if (!validate_ec_p256_pubkey_pem(buf, len)) {
        rlp_log_event(RLP_LOG_WARN, "crypto", "Rejected malformed or non-P256 public key");
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t digest[32] = {0};
    char fp65[65];
    mbedtls_sha256(buf, len, digest, 0);
    bytes_to_hex(digest, 32, fp65);

    if (rlp_crypto_is_key_revoked(fp65)) {
        rlp_log_event(RLP_LOG_WARN, "crypto", "Rejected staged REVOKED key %.16s", fp65);
        return ESP_ERR_INVALID_STATE;
    }

    /* Duplicate-key detection against currently active trusted key */
    if (file_exists(RLP_PUBKEY_PATH, 32, RLP_PEM_MAX - 1)) {
        uint8_t cur_pem[RLP_PEM_MAX];
        char cur_fp[65];
        if (read_pem_and_fp(RLP_PUBKEY_PATH, cur_pem, sizeof(cur_pem), NULL, cur_fp) &&
            strcmp(cur_fp, fp65) == 0) {
            rlp_log_event(RLP_LOG_INFO, "crypto", "Duplicate key %.16s already active", fp65);
            return ESP_ERR_INVALID_SIZE;
        }
    }

    /* Atomic write via .tmp + fflush + rename so interrupted staging never leaves corrupt PEM */
    FILE *f = fopen(RLP_PENDING_TMP_PATH, "wb");
    if (!f) return ESP_FAIL;
    size_t w = fwrite(buf, 1, len, f);
    fflush(f);
    fclose(f);
    if (w != len) {
        unlink(RLP_PENDING_TMP_PATH);
        return ESP_FAIL;
    }
    unlink(RLP_PENDING_KEY_PATH);
    if (rename(RLP_PENDING_TMP_PATH, RLP_PENDING_KEY_PATH) != 0) {
        unlink(RLP_PENDING_TMP_PATH);
        return ESP_FAIL;
    }

    if (out_fp_prefix && out_len >= 17) snprintf(out_fp_prefix, out_len, "%.16s", fp65);
    rlp_log_event(RLP_LOG_WARN, "crypto", "Staged P-256 key %.16s (awaiting physical LCD approval)", fp65);
    log_stack_margin();
    return ESP_OK;
}

esp_err_t rlp_crypto_approve_pending_pubkey(void) {
    if (!file_exists(RLP_PENDING_KEY_PATH, 32, RLP_PEM_MAX - 1)) return ESP_ERR_NOT_FOUND;
    uint8_t pem[RLP_PEM_MAX];
    size_t len = 0;
    char fp65[65];
    if (!read_pem_and_fp(RLP_PENDING_KEY_PATH, pem, sizeof(pem), &len, fp65) ||
        !validate_ec_p256_pubkey_pem(pem, len)) {
        unlink(RLP_PENDING_KEY_PATH);
        return ESP_ERR_INVALID_ARG;
    }
    if (rlp_crypto_is_key_revoked(fp65)) {
        unlink(RLP_PENDING_KEY_PATH);
        return ESP_ERR_INVALID_STATE;
    }

    /* Non-destructive swap: preserve previous active key in release_pub.bak until rename succeeds */
    bool had_active = file_exists(RLP_PUBKEY_PATH, 32, RLP_PEM_MAX - 1);
    if (had_active) {
        unlink(RLP_PUBKEY_BAK_PATH);
        if (rename(RLP_PUBKEY_PATH, RLP_PUBKEY_BAK_PATH) != 0) return ESP_FAIL;
    }
    if (rename(RLP_PENDING_KEY_PATH, RLP_PUBKEY_PATH) != 0) {
        if (had_active) rename(RLP_PUBKEY_BAK_PATH, RLP_PUBKEY_PATH);
        return ESP_FAIL;
    }
    bump_key_version();
    rlp_log_event(RLP_LOG_INFO, "crypto", "APPROVED trusted P-256 key %.16s (v%u)", fp65, get_key_version());
    log_stack_margin();
    return ESP_OK;
}

esp_err_t rlp_crypto_reject_pending_pubkey(void) {
    if (unlink(RLP_PENDING_KEY_PATH) == 0) {
        rlp_log_event(RLP_LOG_INFO, "crypto", "Rejected & removed staged key (active key unchanged)");
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

bool rlp_crypto_verify_key_rotation(const uint8_t *new_pem, size_t new_len,
                                    const uint8_t *auth_sig, size_t sig_len) {
    if (!new_pem || new_len == 0 || !auth_sig || sig_len == 0) return false;
    uint8_t digest[32] = {0};
    mbedtls_sha256(new_pem, new_len, digest, 0);
    return rlp_crypto_verify_ecdsa(digest, auth_sig, sig_len) == RLP_SIG_VERIFIED;
}

rlp_sig_status_t rlp_crypto_verify_ecdsa(
    const uint8_t sha256_digest[32],
    const uint8_t *sig_der,
    size_t sig_len) {
    if (!rlp_crypto_has_pubkey()) return RLP_SIG_NO_PUBKEY;
    if (!sha256_digest || !sig_der || sig_len == 0) return RLP_SIG_INVALID;

    uint8_t pem[RLP_PEM_MAX];
    size_t n = 0;
    char fp65[65];
#ifdef RLP_ROOT_PUBKEY_PEM
    n = strlen(RLP_ROOT_PUBKEY_PEM);
    if (n >= sizeof(pem)) return RLP_SIG_ERROR;
    memcpy(pem, RLP_ROOT_PUBKEY_PEM, n + 1);
    uint8_t d[32] = {0};
    mbedtls_sha256(pem, n, d, 0);
    bytes_to_hex(d, 32, fp65);
#else
    if (!read_pem_and_fp(RLP_PUBKEY_PATH, pem, sizeof(pem), &n, fp65)) return RLP_SIG_ERROR;
#endif
    if (rlp_crypto_is_key_revoked(fp65)) {
        rlp_log_event(RLP_LOG_ERR, "crypto", "Blocked update signed by REVOKED key %.16s", fp65);
        return RLP_SIG_REVOKED_KEY;
    }

    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    int rc = mbedtls_pk_parse_public_key(&pk, pem, n + 1);
    if (rc != 0 || !mbedtls_pk_can_do(&pk, MBEDTLS_PK_ECKEY)) {
        mbedtls_pk_free(&pk);
        rlp_log_event(RLP_LOG_ERR, "crypto", "Pubkey parse/type failed (-0x%04X)", -rc);
        return RLP_SIG_ERROR;
    }
    rc = mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, sha256_digest, 32, sig_der, sig_len);
    mbedtls_pk_free(&pk);
    if (rc == 0) {
        rlp_log_event(RLP_LOG_INFO, "crypto", "Signature VERIFIED (key=%.16s)", fp65);
        return RLP_SIG_VERIFIED;
    }
    rlp_log_event(RLP_LOG_ERR, "crypto", "Signature INVALID (-0x%04X, key=%.16s)", -rc, fp65);
    return RLP_SIG_INVALID;
}

const char *rlp_sig_status_str(rlp_sig_status_t st) {
    switch (st) {
        case RLP_SIG_VERIFIED:    return "VERIFIED";
        case RLP_SIG_NO_PUBKEY:   return "UNSIGNED(no_key)";
        case RLP_SIG_REVOKED_KEY: return "REVOKED_KEY";
        case RLP_SIG_INVALID:     return "INVALID_SIG";
        default:                  return "ERROR";
    }
}
