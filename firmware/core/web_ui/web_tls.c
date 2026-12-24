#include "web_ui/web_tls.h"

#include <stdlib.h>
#include <string.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/asn1.h"
#include "mbedtls/bignum.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/ecp.h"
#include "mbedtls/entropy.h"
#include "mbedtls/md.h"
#include "mbedtls/oid.h"
#include "mbedtls/pk.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include "mbedtls/x509.h"
#include "mbedtls/x509_crt.h"
#include "nvs.h"
#include "rlp_brand.h"
#include "vault/vault.h"

#define RLP_TLS_NVS_NS       "rlp_tls"
#define RLP_TLS_KEY_COMMIT   "commit"
#define RLP_TLS_KEY_CERT     "cert"
#define RLP_TLS_KEY_PRIV     "key"
#define RLP_TLS_KEY_CERT_SHA "cert_sha"
#define RLP_TLS_COMMIT_MAGIC 0x544C5331U /* "TLS1" */

#define RLP_TLS_CERT_BUF_SZ  1024
#define RLP_TLS_KEY_BUF_SZ   256
#define RLP_TLS_TASK_STACK   8192
#define RLP_TLS_RETRY_US     (60LL * 1000000LL)

static SemaphoreHandle_t s_lock = NULL;
static bool              s_ready = false;
static bool              s_busy = false;
static int64_t           s_last_fail_us = 0;
static bool              s_fail_logged = false;

static uint8_t *s_cert_der = NULL;
static size_t   s_cert_len = 0;
static uint8_t *s_key_der = NULL;
static size_t   s_key_len = 0;
static uint8_t  s_fp[RLP_TLS_FP_FULL_BYTES];

typedef struct {
    mbedtls_entropy_context  entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_pk_context       pk;
    mbedtls_x509write_cert   crt;
} tls_gen_ctx_t;

typedef struct {
    mbedtls_entropy_context  entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_x509_crt         crt;
    mbedtls_pk_context       pk;
} tls_val_ctx_t;

/* mbedTLS adds the low-level code to a high-level one, so test both forms. */
static bool is_alloc_error(int rc) {
    int low = -((-rc) & 0x7F);
    int high = -((-rc) & 0xFF80);
    return low == MBEDTLS_ERR_MPI_ALLOC_FAILED || low == MBEDTLS_ERR_ASN1_ALLOC_FAILED ||
           high == MBEDTLS_ERR_X509_ALLOC_FAILED || high == MBEDTLS_ERR_PK_ALLOC_FAILED ||
           high == MBEDTLS_ERR_ECP_ALLOC_FAILED;
}

static void zeroize_and_free(uint8_t *buf, size_t len) {
    if (buf) {
        if (len > 0) mbedtls_platform_zeroize(buf, len);
        free(buf);
    }
}

/* ESP_ERR_NO_MEM means "could not check", so the caller must not replace a good identity. */
static esp_err_t validate_pair(const uint8_t *cert_der, size_t cert_len,
                               const uint8_t *key_der, size_t key_len) {
    static const char kPers[] = "rlp_tls_val";
    if (!cert_der || cert_len == 0 || !key_der || key_len == 0) return ESP_ERR_INVALID_ARG;

    tls_val_ctx_t *v = (tls_val_ctx_t *)calloc(1, sizeof(*v));
    if (!v) return ESP_ERR_NO_MEM;

    mbedtls_entropy_init(&v->entropy);
    mbedtls_ctr_drbg_init(&v->ctr_drbg);
    mbedtls_x509_crt_init(&v->crt);
    mbedtls_pk_init(&v->pk);

    esp_err_t err = ESP_ERR_INVALID_CRC;
    int rc = 0;
    if (mbedtls_ctr_drbg_seed(&v->ctr_drbg, mbedtls_entropy_func, &v->entropy,
                              (const unsigned char *)kPers, sizeof(kPers) - 1) != 0) {
        err = ESP_ERR_NO_MEM;
        goto cleanup;
    }
    rc = mbedtls_x509_crt_parse_der(&v->crt, cert_der, cert_len);
    if (rc == 0) {
        rc = mbedtls_pk_parse_key(&v->pk, key_der, key_len, NULL, 0,
                                  mbedtls_ctr_drbg_random, &v->ctr_drbg);
    }
    if (rc != 0) {
        if (is_alloc_error(rc)) err = ESP_ERR_NO_MEM;
        goto cleanup;
    }
    if (!mbedtls_pk_can_do(&v->pk, MBEDTLS_PK_ECKEY)) {
        goto cleanup;
    }
    const mbedtls_ecp_keypair *ec = mbedtls_pk_ec(v->pk);
    if (!ec || ec->MBEDTLS_PRIVATE(grp).id != MBEDTLS_ECP_DP_SECP256R1) {
        goto cleanup;
    }
    rc = mbedtls_pk_check_pair(&v->crt.pk, &v->pk, mbedtls_ctr_drbg_random, &v->ctr_drbg);
    if (rc != 0) {
        if (is_alloc_error(rc)) err = ESP_ERR_NO_MEM;
        goto cleanup;
    }
    err = ESP_OK;

cleanup:
    mbedtls_pk_free(&v->pk);
    mbedtls_x509_crt_free(&v->crt);
    mbedtls_ctr_drbg_free(&v->ctr_drbg);
    mbedtls_entropy_free(&v->entropy);
    mbedtls_platform_zeroize(v, sizeof(*v));
    free(v);
    return err;
}

/* ESP_ERR_NO_MEM: identity may be fine, retry later. Any other error: make a new one. */
static esp_err_t load_from_nvs(uint8_t **out_cert, size_t *out_cert_len,
                          uint8_t **out_key, size_t *out_key_len,
                          uint8_t out_fp[RLP_TLS_FP_FULL_BYTES]) {
    nvs_handle_t h = 0;
    if (nvs_open(RLP_TLS_NVS_NS, NVS_READONLY, &h) != ESP_OK) return ESP_ERR_NOT_FOUND;

    uint8_t *cert = NULL;
    uint8_t *key = NULL;
    size_t cert_len = 0;
    size_t key_len = 0;
    uint8_t saved_sha[RLP_TLS_FP_FULL_BYTES] = {0};
    uint8_t calc_sha[RLP_TLS_FP_FULL_BYTES] = {0};
    uint32_t commit = 0;
    esp_err_t err = ESP_ERR_NOT_FOUND;

    /* Reject anything written without a completed commit marker (power-loss guard). */
    if (nvs_get_u32(h, RLP_TLS_KEY_COMMIT, &commit) != ESP_OK ||
        commit != RLP_TLS_COMMIT_MAGIC) {
        goto cleanup;
    }
    size_t sha_len = sizeof(saved_sha);
    if (nvs_get_blob(h, RLP_TLS_KEY_CERT_SHA, saved_sha, &sha_len) != ESP_OK ||
        sha_len != sizeof(saved_sha)) {
        goto cleanup;
    }
    if (nvs_get_blob(h, RLP_TLS_KEY_CERT, NULL, &cert_len) != ESP_OK ||
        cert_len == 0 || cert_len > RLP_TLS_CERT_BUF_SZ) {
        goto cleanup;
    }
    const bool vault = rlp_vault_on();
    if (vault) {
        key_len = RLP_TLS_KEY_BUF_SZ;
    } else if (nvs_get_blob(h, RLP_TLS_KEY_PRIV, NULL, &key_len) != ESP_OK ||
               key_len == 0 || key_len > RLP_TLS_KEY_BUF_SZ) {
        goto cleanup;
    }

    cert = (uint8_t *)malloc(cert_len);
    key = (uint8_t *)malloc(key_len);
    if (!cert || !key) {
        err = ESP_ERR_NO_MEM;
        goto cleanup;
    }

    if (nvs_get_blob(h, RLP_TLS_KEY_CERT, cert, &cert_len) != ESP_OK ||
        (!vault && nvs_get_blob(h, RLP_TLS_KEY_PRIV, key, &key_len) != ESP_OK)) {
        goto cleanup;
    }
    if (vault) {
        const esp_err_t ve = rlp_vault_get(RLP_SECRET_TLS, key, &key_len);
        if (ve != ESP_OK) {
            /* Locked or no memory: the key is fine, so no new one. */
            if (ve != ESP_ERR_NOT_FOUND && ve != ESP_ERR_INVALID_CRC) err = ESP_ERR_NO_MEM;
            goto cleanup;
        }
    }
    nvs_close(h);
    h = 0;

    if (mbedtls_sha256(cert, cert_len, calc_sha, 0) != 0 ||
        memcmp(calc_sha, saved_sha, sizeof(saved_sha)) != 0) {
        goto cleanup;
    }
    err = validate_pair(cert, cert_len, key, key_len);
    if (err != ESP_OK) goto cleanup;

    *out_cert = cert;
    *out_cert_len = cert_len;
    *out_key = key;
    *out_key_len = key_len;
    memcpy(out_fp, calc_sha, RLP_TLS_FP_FULL_BYTES);
    cert = NULL;
    key = NULL;

cleanup:
    if (h) nvs_close(h);
    free(cert);
    zeroize_and_free(key, key_len);
    return err;
}

static esp_err_t save_to_nvs(const uint8_t *cert, size_t cert_len,
                             const uint8_t *key, size_t key_len,
                             const uint8_t cert_sha[RLP_TLS_FP_FULL_BYTES]) {
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_TLS_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;

    /* Clear commit marker first so power loss before the final commit forces regeneration. */
    err = nvs_set_u32(h, RLP_TLS_KEY_COMMIT, 0);
    if (err == ESP_OK) err = nvs_commit(h);
    if (err == ESP_OK) err = nvs_set_blob(h, RLP_TLS_KEY_CERT, cert, cert_len);
    if (err == ESP_OK) {
        err = rlp_vault_on() ? rlp_vault_set(RLP_SECRET_TLS, key, key_len)
                             : nvs_set_blob(h, RLP_TLS_KEY_PRIV, key, key_len);
    }
    if (err == ESP_OK) err = nvs_set_blob(h, RLP_TLS_KEY_CERT_SHA, cert_sha, RLP_TLS_FP_FULL_BYTES);
    if (err == ESP_OK) err = nvs_commit(h);
    if (err == ESP_OK) err = nvs_set_u32(h, RLP_TLS_KEY_COMMIT, RLP_TLS_COMMIT_MAGIC);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static esp_err_t generate_identity(uint8_t **out_cert, size_t *out_cert_len,
                                   uint8_t **out_key, size_t *out_key_len,
                                   uint8_t out_fp[RLP_TLS_FP_FULL_BYTES]) {
    static const char kPers[] = "rlp_tls_gen";
    static const char kDns[]  = "overseer.local";
    const size_t dns_len = sizeof(kDns) - 1;

    tls_gen_ctx_t *g = (tls_gen_ctx_t *)calloc(1, sizeof(*g));
    uint8_t *cert_work = (uint8_t *)malloc(RLP_TLS_CERT_BUF_SZ);
    uint8_t *key_work = (uint8_t *)malloc(RLP_TLS_KEY_BUF_SZ);
    uint8_t *cert_out = NULL;
    uint8_t *key_out = NULL;
    size_t cert_len = 0;
    size_t key_len = 0;
    esp_err_t err = ESP_FAIL;

    if (g) {
        mbedtls_entropy_init(&g->entropy);
        mbedtls_ctr_drbg_init(&g->ctr_drbg);
        mbedtls_pk_init(&g->pk);
        mbedtls_x509write_crt_init(&g->crt);
    }
    if (!g || !cert_work || !key_work) {
        err = ESP_ERR_NO_MEM;
        goto cleanup;
    }

    int rc = mbedtls_ctr_drbg_seed(&g->ctr_drbg, mbedtls_entropy_func, &g->entropy,
                                   (const unsigned char *)kPers, sizeof(kPers) - 1);
    if (rc != 0) goto cleanup;

    rc = mbedtls_pk_setup(&g->pk, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
    if (rc != 0) goto cleanup;

    rc = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(g->pk),
                             mbedtls_ctr_drbg_random, &g->ctr_drbg);
    if (rc != 0) goto cleanup;

    uint8_t serial[16];
    rc = mbedtls_ctr_drbg_random(&g->ctr_drbg, serial, sizeof(serial));
    if (rc != 0) goto cleanup;
    serial[0] &= 0x7FU;
    if (serial[0] == 0) serial[0] = 0x01U;

    mbedtls_x509write_crt_set_version(&g->crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&g->crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&g->crt, &g->pk);
    mbedtls_x509write_crt_set_issuer_key(&g->crt, &g->pk);

    rc = mbedtls_x509write_crt_set_serial_raw(&g->crt, serial, sizeof(serial));
    if (rc != 0) goto cleanup;
    rc = mbedtls_x509write_crt_set_subject_name(&g->crt, "CN=" RLP_BRAND_NAME);
    if (rc != 0) goto cleanup;
    rc = mbedtls_x509write_crt_set_issuer_name(&g->crt, "CN=" RLP_BRAND_NAME);
    if (rc != 0) goto cleanup;
    rc = mbedtls_x509write_crt_set_validity(&g->crt, "20260101000000", "20451231235959");
    if (rc != 0) goto cleanup;
    rc = mbedtls_x509write_crt_set_basic_constraints(&g->crt, 0, -1);
    if (rc != 0) goto cleanup;
    rc = mbedtls_x509write_crt_set_key_usage(&g->crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
    if (rc != 0) goto cleanup;

    mbedtls_asn1_sequence eku = {
        .buf = {
            .tag = MBEDTLS_ASN1_OID,
            .len = MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH),
            .p = (unsigned char *)MBEDTLS_OID_SERVER_AUTH,
        },
        .next = NULL,
    };
    rc = mbedtls_x509write_crt_set_ext_key_usage(&g->crt, &eku);
    if (rc != 0) goto cleanup;

    /* SubjectAltName: SEQUENCE { [2] IMPLICIT IA5String "overseer.local" } */
    uint8_t san[4 + sizeof(kDns)];
    san[0] = MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE;
    san[1] = (uint8_t)(2 + dns_len);
    san[2] = 0x82U;
    san[3] = (uint8_t)dns_len;
    memcpy(&san[4], kDns, dns_len);
    rc = mbedtls_x509write_crt_set_extension(&g->crt,
                                              MBEDTLS_OID_SUBJECT_ALT_NAME,
                                              MBEDTLS_OID_SIZE(MBEDTLS_OID_SUBJECT_ALT_NAME),
                                              0, san, 4 + dns_len);
    if (rc != 0) goto cleanup;

    int clen = mbedtls_x509write_crt_der(&g->crt, cert_work, RLP_TLS_CERT_BUF_SZ,
                                         mbedtls_ctr_drbg_random, &g->ctr_drbg);
    if (clen <= 0) goto cleanup;
    cert_len = (size_t)clen;

    int klen = mbedtls_pk_write_key_der(&g->pk, key_work, RLP_TLS_KEY_BUF_SZ);
    if (klen <= 0) goto cleanup;
    key_len = (size_t)klen;

    const uint8_t *cert_src = cert_work + RLP_TLS_CERT_BUF_SZ - cert_len;
    const uint8_t *key_src = key_work + RLP_TLS_KEY_BUF_SZ - key_len;

    uint8_t fp[RLP_TLS_FP_FULL_BYTES] = {0};
    if (mbedtls_sha256(cert_src, cert_len, fp, 0) != 0) goto cleanup;
    err = validate_pair(cert_src, cert_len, key_src, key_len);
    if (err != ESP_OK) goto cleanup;

    err = save_to_nvs(cert_src, cert_len, key_src, key_len, fp);
    if (err != ESP_OK) goto cleanup;

    cert_out = (uint8_t *)malloc(cert_len);
    key_out = (uint8_t *)malloc(key_len);
    if (!cert_out || !key_out) {
        err = ESP_ERR_NO_MEM;
        goto cleanup;
    }
    memcpy(cert_out, cert_src, cert_len);
    memcpy(key_out, key_src, key_len);
    memcpy(out_fp, fp, sizeof(fp));

    *out_cert = cert_out;
    *out_cert_len = cert_len;
    *out_key = key_out;
    *out_key_len = key_len;
    cert_out = NULL;
    key_out = NULL;
    err = ESP_OK;

cleanup:
    free(cert_out);
    zeroize_and_free(key_out, key_len);
    free(cert_work);
    zeroize_and_free(key_work, RLP_TLS_KEY_BUF_SZ);
    if (g) {
        mbedtls_x509write_crt_free(&g->crt);
        mbedtls_pk_free(&g->pk);
        mbedtls_ctr_drbg_free(&g->ctr_drbg);
        mbedtls_entropy_free(&g->entropy);
        mbedtls_platform_zeroize(g, sizeof(*g));
        free(g);
    }
    return err;
}

static void tls_id_task(void *arg) {
    (void)arg;
    uint8_t *cert = NULL;
    size_t cert_len = 0;
    uint8_t *key = NULL;
    size_t key_len = 0;
    uint8_t fp[RLP_TLS_FP_FULL_BYTES] = {0};
    bool generated = false;
    esp_err_t err = load_from_nvs(&cert, &cert_len, &key, &key_len, fp);
    if (err != ESP_OK && err != ESP_ERR_NO_MEM) {
        generated = true;
        err = generate_identity(&cert, &cert_len, &key, &key_len, fp);
    }

    char fp_short[RLP_TLS_FP_SHORT_STR_LEN] = {0};
    if (err == ESP_OK) {
        rlp_tls_format_fp_short(fp, fp_short);
    }

    bool log_fail = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (err == ESP_OK) {
        free(s_cert_der);
        zeroize_and_free(s_key_der, s_key_len);
        s_cert_der = cert;
        s_cert_len = cert_len;
        s_key_der = key;
        s_key_len = key_len;
        memcpy(s_fp, fp, sizeof(fp));
        s_ready = true;
        s_last_fail_us = 0;
        s_fail_logged = false;
        cert = NULL;
        key = NULL;
    } else {
        s_ready = false;
        s_last_fail_us = esp_timer_get_time();
        if (!s_fail_logged) {
            s_fail_logged = true;
            log_fail = true;
        }
    }
    s_busy = false;
    xSemaphoreGive(s_lock);

    free(cert);
    zeroize_and_free(key, key_len);

    if (err == ESP_OK) {
        rlp_log_event(RLP_LOG_INFO, "tls", "%s TLS identity (cert %u B, fp %s, min stack %u B)",
                      generated ? "Generated" : "Loaded",
                      (unsigned)cert_len, fp_short,
                      (unsigned)uxTaskGetStackHighWaterMark(NULL));
    } else if (log_fail) {
        rlp_log_event(RLP_LOG_ERR, "tls", "TLS identity setup failed: %s (retry in 60s)",
                      esp_err_to_name(err));
    }
    vTaskDelete(NULL);
}

void rlp_web_tls_forget_secrets(void) {
    if (s_key_der) mbedtls_platform_zeroize(s_key_der, s_key_len);
}

esp_err_t rlp_web_tls_ensure_ready(void) {
    if (rlp_vault_locked()) return ESP_ERR_INVALID_STATE;
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) return ESP_ERR_NO_MEM;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_ready) {
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }
    if (s_busy) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    int64_t now = esp_timer_get_time();
    if (s_last_fail_us != 0 && (now - s_last_fail_us) < RLP_TLS_RETRY_US) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_busy = true;
    xSemaphoreGive(s_lock);

    BaseType_t ok = xTaskCreate(tls_id_task, "rlp_tls", RLP_TLS_TASK_STACK, NULL, 4, NULL);
    if (ok != pdPASS) {
        bool log_fail = false;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_busy = false;
        s_last_fail_us = now;
        if (!s_fail_logged) {
            s_fail_logged = true;
            log_fail = true;
        }
        xSemaphoreGive(s_lock);
        if (log_fail) {
            rlp_log_event(RLP_LOG_ERR, "tls", "TLS worker task create failed (retry in 60s)");
        }
        return ESP_ERR_NO_MEM;
    }
    return ESP_ERR_INVALID_STATE;
}

bool rlp_web_tls_is_ready(void) {
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool r = s_ready;
    xSemaphoreGive(s_lock);
    return r;
}

const uint8_t *rlp_web_tls_cert_der(size_t *out_len) {
    if (!s_lock) return NULL;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const uint8_t *p = s_ready ? s_cert_der : NULL;
    if (out_len) *out_len = s_ready ? s_cert_len : 0;
    xSemaphoreGive(s_lock);
    return p;
}

const uint8_t *rlp_web_tls_key_der(size_t *out_len) {
    if (!s_lock) return NULL;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const uint8_t *p = s_ready ? s_key_der : NULL;
    if (out_len) *out_len = s_ready ? s_key_len : 0;
    xSemaphoreGive(s_lock);
    return p;
}

bool rlp_web_tls_get_fp_short(char out[RLP_TLS_FP_SHORT_STR_LEN]) {
    uint8_t fp[RLP_TLS_FP_FULL_BYTES];
    if (!rlp_web_tls_get_fp_bytes(fp)) {
        if (out) out[0] = '\0';
        return false;
    }
    return rlp_tls_format_fp_short(fp, out);
}

bool rlp_web_tls_get_fp_full(char out[RLP_TLS_FP_FULL_STR_LEN]) {
    uint8_t fp[RLP_TLS_FP_FULL_BYTES];
    if (!rlp_web_tls_get_fp_bytes(fp)) {
        if (out) out[0] = '\0';
        return false;
    }
    return rlp_tls_format_fp_full(fp, out);
}

bool rlp_web_tls_get_fp_bytes(uint8_t out[RLP_TLS_FP_FULL_BYTES]) {
    if (!out || !s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool r = s_ready;
    if (r) memcpy(out, s_fp, sizeof(s_fp));
    xSemaphoreGive(s_lock);
    return r;
}
