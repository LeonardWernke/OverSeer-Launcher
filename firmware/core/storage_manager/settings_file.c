#include "storage_manager/settings_file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "configuration_manager/configuration_manager.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "system_manager/destruct.h"
#include "vault/vault.h"

#ifndef TMP_PATH
#define TMP_PATH  RLP_SF_PATH ".part"
#endif
#define ALL_MAX   16384U /* The settings area has 16 KB */
#define BUSY_NS   "seer_sfile"
#define BUSY_KEY  "busy"
#define ROOM      24U    /* Entries that stay free */
#define TOTAL     378U   /* Entries of the area without the page that NVS keeps free */

static const char *const k_ns[] = { "rlp_cfg", "rlp_sec", "rlp_tls", "seer_vault", "seer_web", "seer_pref", "seer_dead" };

/* These stay on the board as they are. */
static const char *const k_keep[][2] = {
    { "rlp_sec", "last_app" }, { "seer_pref", "board" }, { "seer_pref", "sd_pins" }, { "seer_pref", "lcd_bus" }, { "seer_pref", "started" },
};
/* These are not in the file, and a restore removes them: older copies, web sign-ins, and counters. */
static const char *const k_leave[][2] = {
    { "rlp_cfg", "cfg_prev" }, { "rlp_sec", "pin_fails" }, { "rlp_sec", "wifi_ch" }, { "seer_web", "keep" }, { "seer_vault", "scrub" },
};

typedef struct __attribute__((packed)) {
    char     ns[16], key[16];
    uint8_t  type; /* nvs_type_t */
    uint8_t  zero;
    uint16_t len;
} entry_t;

typedef struct { uint8_t *d; size_t n; } mem_t;

static const uint8_t k_magic[4] = { 'O', 'S', 'B', '1' };

static bool listed(const char *const (*list)[2], size_t n, const char *ns, const char *key) {
    for (size_t i = 0; i < n; ++i) if (strcmp(list[i][0], ns) == 0 && strcmp(list[i][1], key) == 0) return true;
    return false;
}
#define KEPT(ns, key) listed(k_keep, sizeof(k_keep) / sizeof(k_keep[0]), ns, key)
#define LEFT(ns, key) listed(k_leave, sizeof(k_leave) / sizeof(k_leave[0]), ns, key)

static bool ours(const char *ns) {
    for (size_t i = 0; i < sizeof(k_ns) / sizeof(k_ns[0]); ++i) if (strcmp(k_ns[i], ns) == 0) return true;
    return false;
}

static void drop(mem_t *m) {
    if (m->d) mbedtls_platform_zeroize(m->d, m->n);
    free(m->d);
    m->d = NULL;
}

bool rlp_sf_there(void) {
    struct stat st;
    return stat(RLP_SF_PATH, &st) == 0;
}

/* ---- the settings area ---- */
/* out NULL: only the length. */
static esp_err_t get(nvs_handle_t h, const char *key, nvs_type_t type, void *out, size_t *len) {
    switch (type) {
        case NVS_TYPE_U8:   *len = 1; return out ? nvs_get_u8(h, key, out) : ESP_OK;
        case NVS_TYPE_U16: { /* out need not be even */
            uint16_t w = 0;
            *len = sizeof(w);
            const esp_err_t err = out ? nvs_get_u16(h, key, &w) : ESP_OK;
            if (out) memcpy(out, &w, sizeof(w));
            return err;
        }
        case NVS_TYPE_U32: {
            uint32_t l = 0;
            *len = sizeof(l);
            const esp_err_t err = out ? nvs_get_u32(h, key, &l) : ESP_OK;
            if (out) memcpy(out, &l, sizeof(l));
            return err;
        }
        case NVS_TYPE_STR:  return nvs_get_str(h, key, out, len);
        case NVS_TYPE_BLOB: return nvs_get_blob(h, key, out, len);
        default:            return ESP_ERR_NOT_SUPPORTED;
    }
}

static esp_err_t set(nvs_handle_t h, const entry_t *e, const uint8_t *d) {
    uint16_t w;
    uint32_t l;
    switch ((nvs_type_t)e->type) {
        case NVS_TYPE_U8:   return nvs_set_u8(h, e->key, d[0]);
        case NVS_TYPE_U16:  memcpy(&w, d, sizeof(w)); return nvs_set_u16(h, e->key, w);
        case NVS_TYPE_U32:  memcpy(&l, d, sizeof(l)); return nvs_set_u32(h, e->key, l);
        case NVS_TYPE_STR:  return nvs_set_str(h, e->key, (const char *)d);
        case NVS_TYPE_BLOB: return nvs_set_blob(h, e->key, d, e->len);
        default:            return ESP_ERR_NOT_SUPPORTED;
    }
}

/* What goes into the file. */
static esp_err_t walk(mem_t *m, size_t cap) {
    if (m->d) memcpy(m->d, k_magic, sizeof(k_magic));
    m->n = sizeof(k_magic);
    nvs_iterator_t it = NULL;
    esp_err_t err = nvs_entry_find(NVS_DEFAULT_PART_NAME, NULL, NVS_TYPE_ANY, &it);
    while (err == ESP_OK) {
        nvs_entry_info_t i;
        nvs_entry_info(it, &i);
        if (ours(i.namespace_name) && !KEPT(i.namespace_name, i.key) && !LEFT(i.namespace_name, i.key)) {
            nvs_handle_t h;
            entry_t e = { .type = (uint8_t)i.type };
            snprintf(e.ns, sizeof(e.ns), "%s", i.namespace_name);
            snprintf(e.key, sizeof(e.key), "%s", i.key);
            size_t len = 0;
            err = nvs_open(e.ns, NVS_READONLY, &h);
            if (err != ESP_OK) break;
            err = get(h, e.key, i.type, NULL, &len);
            if (err == ESP_OK && m->n + sizeof(e) + len > cap) err = ESP_ERR_INVALID_SIZE;
            if (err == ESP_OK && m->d) err = get(h, e.key, i.type, m->d + m->n + sizeof(e), &len);
            nvs_close(h);
            if (err != ESP_OK) break;
            e.len = (uint16_t)len;
            if (m->d) memcpy(m->d + m->n, &e, sizeof(e));
            m->n += sizeof(e) + len;
        }
        err = nvs_entry_next(&it);
    }
    nvs_release_iterator(it);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

static esp_err_t collect(mem_t *m) {
    m->d = NULL; /* The first time only counts */
    esp_err_t err = walk(m, ALL_MAX);
    if (err != ESP_OK) return err;
    const size_t n = m->n;
    m->d = calloc(1, n);
    err = m->d ? walk(m, n) : ESP_ERR_NO_MEM;
    if (err == ESP_OK && m->n != n) err = ESP_ERR_INVALID_STATE; /* Something was deleted meanwhile */
    return err;
}

/* All or nothing: a file that has one wrong entry is not used. need: entries of NVS it takes. */
static esp_err_t look_through(const mem_t *m, uint32_t *need) {
    size_t at = sizeof(k_magic);
    if (m->n < at || memcmp(m->d, k_magic, 3) != 0) return ESP_ERR_NOT_SUPPORTED;
    if (m->d[3] != k_magic[3]) return ESP_ERR_INVALID_VERSION;
    *need = 0;
    while (at < m->n) {
        entry_t e;
        if (m->n - at < sizeof(e)) return ESP_ERR_INVALID_CRC;
        memcpy(&e, m->d + at, sizeof(e));
        at += sizeof(e);
        if (e.ns[15] || e.key[15] || !e.key[0] || !ours(e.ns) || e.len > m->n - at) return ESP_ERR_INVALID_CRC;
        const bool num = e.type == NVS_TYPE_U8 || e.type == NVS_TYPE_U16 || e.type == NVS_TYPE_U32;
        const bool ok = num ? e.len == (e.type == NVS_TYPE_U8 ? 1U : e.type == NVS_TYPE_U16 ? 2U : 4U)
                        : e.type == NVS_TYPE_STR ? e.len > 0U && m->d[at + e.len - 1U] == '\0'
                                                 : e.type == NVS_TYPE_BLOB;
        if (!ok) return ESP_ERR_INVALID_CRC;
        *need += num ? 1U : 3U + (e.len + 31U) / 32U;
        at += e.len;
    }
    return *need + ROOM <= TOTAL ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

static esp_err_t remove_all(void) {
    for (;;) {
        nvs_iterator_t it = NULL;
        nvs_entry_info_t i;
        esp_err_t err = nvs_entry_find(NVS_DEFAULT_PART_NAME, NULL, NVS_TYPE_ANY, &it);
        bool found = false;
        while (err == ESP_OK) {
            nvs_entry_info(it, &i);
            found = ours(i.namespace_name) && !KEPT(i.namespace_name, i.key);
            if (found) break;
            err = nvs_entry_next(&it);
        }
        nvs_release_iterator(it);
        if (!found) return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
        nvs_handle_t h; /* Changing the area makes the list invalid, so it starts again after each one */
        err = nvs_open(i.namespace_name, NVS_READWRITE, &h);
        if (err == ESP_OK) {
            err = nvs_erase_key(h, i.key);
            if (err == ESP_OK) err = nvs_commit(h);
            nvs_close(h);
        }
        if (err != ESP_OK) return err;
    }
}

/* The touch settings fit the panel of this board, so they stay. */
static void adapt(const entry_t *e, uint8_t *d) {
    if (strcmp(e->ns, "seer_dead") == 0) {
        rlp_destruct_make_fresh(d, e->len);
    } else if (strcmp(e->ns, "rlp_cfg") == 0 && e->len == sizeof(rlp_config_t) && rlp_cfg_get()->touch_cal_valid) {
        rlp_config_t *c = malloc(sizeof(*c));
        if (!c) return;
        const rlp_config_t *own = rlp_cfg_get();
        memcpy(c, d, sizeof(*c));
        if (rlp_cfg_validate(c)) {
            c->touch_cal_valid = own->touch_cal_valid;
            c->touch_invert_x = own->touch_invert_x;
            c->touch_invert_y = own->touch_invert_y;
            c->touch_swap_xy = own->touch_swap_xy;
            memcpy(c->touch_cal, own->touch_cal, sizeof(c->touch_cal));
            rlp_cfg_seal(c);
            memcpy(d, c, sizeof(*c));
        }
        mbedtls_platform_zeroize(c, sizeof(*c));
        free(c);
    }
}

static esp_err_t write_all(mem_t *m, bool change) {
    esp_err_t err = remove_all();
    for (size_t at = sizeof(k_magic); err == ESP_OK && at < m->n;) {
        entry_t e;
        memcpy(&e, m->d + at, sizeof(e));
        at += sizeof(e);
        nvs_handle_t h;
        if (change) adapt(&e, m->d + at);
        err = nvs_open(e.ns, NVS_READWRITE, &h);
        if (err == ESP_OK) {
            err = set(h, &e, m->d + at);
            if (err == ESP_OK) err = nvs_commit(h);
            nvs_close(h);
        }
        at += e.len;
    }
    return err;
}

static esp_err_t mark(bool busy) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(BUSY_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = busy ? nvs_set_u8(h, BUSY_KEY, 1) : nvs_erase_key(h, BUSY_KEY);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

bool rlp_sf_clean_cut(void) {
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open(BUSY_NS, NVS_READONLY, &h) != ESP_OK) return false;
    const bool cut = nvs_get_u8(h, BUSY_KEY, &v) == ESP_OK;
    nvs_close(h);
    if (cut && remove_all() == ESP_OK) mark(false);
    return cut;
}

/* ---- the file ---- */
static esp_err_t load(const char *path, const uint8_t key[RLP_CF_KEY_LEN], mem_t *m, uint32_t *need) {
    m->d = NULL;
    m->n = 0;
    rlp_cfile_t *f;
    uint32_t size;
    esp_err_t err = rlp_cf_open(path, key, &f, &size);
    if (err != ESP_OK) return err;
    if (size > ALL_MAX) err = ESP_ERR_INVALID_CRC;
    /* Reading wants room for whole blocks */
    if (err == ESP_OK && !(m->d = calloc(size / RLP_CF_BLOCK + 1U, RLP_CF_BLOCK))) err = ESP_ERR_NO_MEM;
    size_t n = 1;
    while (err == ESP_OK && n > 0U) {
        n = 0;
        if (m->n < size) err = rlp_cf_read(f, m->d + m->n, &n);
        m->n += n;
    }
    rlp_cf_close(f);
    if (err == ESP_OK) err = look_through(m, need);
    if (err != ESP_OK) drop(m);
    return err;
}

esp_err_t rlp_sf_save(const uint8_t key[RLP_CF_KEY_LEN]) {
    mem_t m;
    uint32_t need;
    esp_err_t err = collect(&m);
    if (err == ESP_OK) err = look_through(&m, &need);
    struct stat st;
    if (err == ESP_OK && stat(RLP_SF_DIR, &st) != 0 && mkdir(RLP_SF_DIR, 0755) != 0) err = ESP_FAIL;
    uint8_t salt[RLP_CF_SALT_LEN];
    rlp_cfile_t *f = NULL;
    if (err == ESP_OK) err = rlp_vault_random(salt, sizeof(salt));
    if (err == ESP_OK) err = rlp_cf_create(TMP_PATH, key, salt, &f);
    uint8_t *b = err == ESP_OK ? malloc(RLP_CF_BLOCK) : NULL; /* Writing changes it, and m is compared later */
    if (err == ESP_OK && !b) err = ESP_ERR_NO_MEM;
    for (size_t at = 0; err == ESP_OK && at < m.n;) {
        const size_t n = m.n - at < RLP_CF_BLOCK ? m.n - at : RLP_CF_BLOCK;
        memcpy(b, m.d + at, n);
        at += n;
        err = rlp_cf_write(f, b, n, at == m.n);
    }
    if (b) mbedtls_platform_zeroize(b, RLP_CF_BLOCK);
    free(b);
    if (rlp_cf_close(f) != ESP_OK && err == ESP_OK) err = ESP_FAIL;
    if (err == ESP_OK) {
        mem_t back;
        err = load(TMP_PATH, key, &back, &need);
        if (err == ESP_OK && (back.n != m.n || memcmp(back.d, m.d, m.n) != 0)) err = ESP_ERR_INVALID_CRC;
        drop(&back);
    }
    if (err == ESP_OK) {
        unlink(RLP_SF_PATH);
        if (rename(TMP_PATH, RLP_SF_PATH) != 0) err = ESP_FAIL;
    }
    if (err != ESP_OK) unlink(TMP_PATH);
    drop(&m);
    return err;
}

esp_err_t rlp_sf_check(const uint8_t key[RLP_CF_KEY_LEN]) {
    mem_t m;
    uint32_t need;
    const esp_err_t err = load(RLP_SF_PATH, key, &m, &need);
    drop(&m);
    return err;
}

esp_err_t rlp_sf_restore(const uint8_t key[RLP_CF_KEY_LEN]) {
    mem_t m, old = { 0 };
    uint32_t need;
    esp_err_t err = load(RLP_SF_PATH, key, &m, &need);
    if (err == ESP_OK) err = collect(&old);
    if (err == ESP_OK) err = mark(true);
    if (err == ESP_OK) {
        err = write_all(&m, true);
        const bool back = err != ESP_OK;
        if ((!back || write_all(&old, false) == ESP_OK) && mark(false) != ESP_OK) mark(false); /* Otherwise the next start removes all */
        rlp_vault_scrub_later(); /* The passwords from before are still in erased entries */
    }
    drop(&m);
    drop(&old);
    return err;
}
