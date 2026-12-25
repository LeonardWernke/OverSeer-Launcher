#include "vault/vault_plain.h"

#include <stdlib.h>
#include <string.h>
#include "mbedtls/platform_util.h"
#include "nvs.h"

#define CFG_NS   "rlp_cfg"
#define CFG_KEY  "cfg_bin"
#define CFG_PREV "cfg_prev"
#define SEC_NS   "rlp_sec"
#define TLS_NS   "rlp_tls"

/* What is erased while the vault is on. rlp_tls keeps its certificate, which is public. */
static const struct { const char *ns, *key; } k_keys[] = {
    { SEC_NS, "ap_pass" }, { SEC_NS, "ap_name" }, { SEC_NS, "gh_pat" }, { SEC_NS, "web_pin" },
    { SEC_NS, "mac_key" }, { SEC_NS, "vpn" }, { SEC_NS, "relay" }, { TLS_NS, "key" }, { "seer_web", "keep" },
};

static esp_err_t get(const char *ns, const char *key, bool text, void *out, size_t *len) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(ns, NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = text ? nvs_get_str(h, key, out, len) : nvs_get_blob(h, key, out, len);
        nvs_close(h);
    }
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_ERR_NOT_FOUND : err;
}

static esp_err_t put(const char *ns, const char *key, bool text, const void *data, size_t len) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(ns, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = !data ? nvs_erase_key(h, key) : text ? nvs_set_str(h, key, data) : nvs_set_blob(h, key, data, len);
    if (!data && err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static bool there(const char *ns, const char *key) {
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) return false;
    size_t n = 0;
    const bool yes = nvs_get_blob(h, key, NULL, &n) == ESP_OK || nvs_get_str(h, key, NULL, &n) == ESP_OK;
    nvs_close(h);
    return yes;
}

/* A text of at most max - 1 characters, filled up with zeros. */
static esp_err_t get_text(const char *key, char *out, size_t max) {
    memset(out, 0, max);
    size_t n = 0;
    esp_err_t err = get(SEC_NS, key, true, NULL, &n);
    if (err != ESP_OK) return err;
    if (n < 2U || n > max) return ESP_ERR_NOT_FOUND; /* Empty, or too long to have ever been used */
    return get(SEC_NS, key, true, out, &n);
}

/* ESP_ERR_NOT_FOUND: no settings that can be used. */
static esp_err_t read_cfg(const char *key, rlp_config_t *c) {
    size_t n = sizeof(*c);
    esp_err_t err = get(CFG_NS, key, false, NULL, &n);
    if (err != ESP_OK) return err;
    if (n != sizeof(*c)) return ESP_ERR_NOT_FOUND;
    err = get(CFG_NS, key, false, c, &n);
    if (err != ESP_OK) return err;
    return rlp_cfg_validate(c) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static bool has_nets(const rlp_config_t *c) {
    const uint8_t *b = (const uint8_t *)c->saved_nets;
    uint8_t any = c->saved_net_count;
    for (size_t i = 0; i < sizeof(c->saved_nets); ++i) any |= b[i];
    return any != 0U;
}

static void set_nets(rlp_config_t *c, const rlp_secret_nets_t *n) {
    memset(c->saved_nets, 0, sizeof(c->saved_nets));
    c->saved_net_count = 0;
    if (n) {
        memcpy(c->saved_nets, n->nets, sizeof(c->saved_nets));
        c->saved_net_count = n->count;
    }
    rlp_cfg_seal(c);
}

static void drop(void *p, size_t len) {
    if (p) mbedtls_platform_zeroize(p, len);
    free(p);
}

esp_err_t rlp_plain_read(rlp_secret_t id, void *out, size_t *len) {
    const size_t cap = *len;
    esp_err_t err;
    switch (id) {
        case RLP_SECRET_NETS: {
            *len = sizeof(rlp_secret_nets_t);
            if (cap < *len) return ESP_ERR_INVALID_SIZE;
            rlp_config_t *c = malloc(sizeof(*c));
            if (!c) return ESP_ERR_NO_MEM;
            err = read_cfg(CFG_KEY, c);
            if (err == ESP_OK) {
                rlp_secret_nets_t *n = out;
                n->count = c->saved_net_count;
                memcpy(n->nets, c->saved_nets, sizeof(n->nets));
            }
            drop(c, sizeof(*c));
            return err;
        }
        case RLP_SECRET_AP: {
            *len = sizeof(rlp_secret_ap_t);
            if (cap < *len) return ESP_ERR_INVALID_SIZE;
            rlp_secret_ap_t *a = out;
            err = get_text("ap_pass", a->pass, sizeof(a->pass));
            if (err != ESP_OK) return err;
            err = get_text("ap_name", a->name, sizeof(a->name));
            return err == ESP_ERR_NOT_FOUND ? ESP_OK : err;
        }
        case RLP_SECRET_PAT:
        case RLP_SECRET_PIN:
            *len = id == RLP_SECRET_PAT ? RLP_SECRET_PAT_LEN : RLP_SECRET_PIN_LEN;
            if (cap < *len) return ESP_ERR_INVALID_SIZE;
            return get_text(id == RLP_SECRET_PAT ? "gh_pat" : "web_pin", out, *len);
        case RLP_SECRET_MAC:
            return get(SEC_NS, "mac_key", false, out, len);
        case RLP_SECRET_VPN:
            return get(SEC_NS, "vpn", false, out, len);
        case RLP_SECRET_RELAY:
            return get(SEC_NS, "relay", false, out, len);
        case RLP_SECRET_TLS:
            return get(TLS_NS, "key", false, out, len);
        default:
            return ESP_ERR_INVALID_ARG;
    }
}

esp_err_t rlp_plain_write(rlp_secret_t id, const void *data, size_t len) {
    esp_err_t err;
    switch (id) {
        case RLP_SECRET_NETS: {
            if (len != sizeof(rlp_secret_nets_t)) return ESP_ERR_INVALID_SIZE;
            rlp_config_t *c = malloc(sizeof(*c));
            if (!c) return ESP_ERR_NO_MEM;
            err = read_cfg(CFG_KEY, c);
            if (err == ESP_ERR_NOT_FOUND) {
                rlp_cfg_set_defaults(c);
                err = ESP_OK;
            }
            if (err == ESP_OK) {
                set_nets(c, data);
                err = put(CFG_NS, CFG_KEY, false, c, sizeof(*c));
            }
            drop(c, sizeof(*c));
            return err;
        }
        case RLP_SECRET_AP: {
            if (len != sizeof(rlp_secret_ap_t)) return ESP_ERR_INVALID_SIZE;
            const rlp_secret_ap_t *a = data;
            err = a->name[0] ? put(SEC_NS, "ap_name", true, a->name, 0) : ESP_OK;
            return err == ESP_OK ? put(SEC_NS, "ap_pass", true, a->pass, 0) : err;
        }
        case RLP_SECRET_PAT:
            return put(SEC_NS, "gh_pat", true, data, 0);
        case RLP_SECRET_PIN:
            return put(SEC_NS, "web_pin", true, data, 0);
        case RLP_SECRET_MAC:
            return put(SEC_NS, "mac_key", false, data, len);
        case RLP_SECRET_VPN:
            return put(SEC_NS, "vpn", false, data, len);
        case RLP_SECRET_RELAY:
            return put(SEC_NS, "relay", false, data, len);
        case RLP_SECRET_TLS:
            return put(TLS_NS, "key", false, data, len);
        default:
            return ESP_ERR_INVALID_ARG;
    }
}

/* Settings in flash that hold networks, or that cannot be read and so may hold some. */
static bool cfg_dirty(const char *key, rlp_config_t *c) {
    if (!there(CFG_NS, key)) return false;
    return read_cfg(key, c) != ESP_OK || has_nets(c);
}

bool rlp_plain_present(void) {
    for (size_t i = 0; i < sizeof(k_keys) / sizeof(k_keys[0]); ++i) {
        if (there(k_keys[i].ns, k_keys[i].key)) return true;
    }
    rlp_config_t *c = malloc(sizeof(*c));
    if (!c) return true;
    const bool yes = cfg_dirty(CFG_KEY, c) || cfg_dirty(CFG_PREV, c);
    drop(c, sizeof(*c));
    return yes;
}

/* An older launcher may have left settings in its own format. */
static bool read_old_cfg(rlp_config_t *c) {
    union { rlp_config_v1_t v1; rlp_config_v2_t v2; rlp_config_v3_t v3; } *o = malloc(sizeof(*o));
    if (!o) return false;
    size_t n = sizeof(*o);
    bool ok = get(CFG_NS, CFG_KEY, false, o, &n) == ESP_OK;
    if (ok) {
        ok = n == sizeof(o->v3) ? rlp_cfg_migrate_v3(&o->v3, c)
           : n == sizeof(o->v2) ? rlp_cfg_migrate_v2(&o->v2, c)
           : n == sizeof(o->v1) && rlp_cfg_migrate_v1(&o->v1, c);
    }
    drop(o, sizeof(*o));
    return ok;
}

esp_err_t rlp_plain_purge(void) {
    rlp_config_t *c = malloc(sizeof(*c));
    if (!c) return ESP_ERR_NO_MEM;
    esp_err_t err = ESP_OK;
    if (cfg_dirty(CFG_KEY, c)) {
        const esp_err_t re = read_cfg(CFG_KEY, c);
        if (re != ESP_OK && re != ESP_ERR_NOT_FOUND) {
            err = re; /* Flash or memory trouble: keep the settings and try at the next start */
        } else if (re == ESP_OK || read_old_cfg(c) || read_cfg(CFG_PREV, c) == ESP_OK) {
            set_nets(c, NULL);
            err = put(CFG_NS, CFG_KEY, false, c, sizeof(*c));
        } else {
            err = put(CFG_NS, CFG_KEY, false, NULL, 0);
        }
    }
    if (err == ESP_OK && cfg_dirty(CFG_PREV, c)) err = put(CFG_NS, CFG_PREV, false, NULL, 0);
    drop(c, sizeof(*c));
    for (size_t i = 0; i < sizeof(k_keys) / sizeof(k_keys[0]); ++i) {
        const esp_err_t e = there(k_keys[i].ns, k_keys[i].key) ? put(k_keys[i].ns, k_keys[i].key, false, NULL, 0) : ESP_OK;
        if (err == ESP_OK) err = e;
    }
    return err;
}
