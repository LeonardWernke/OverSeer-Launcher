/* The backup of all settings, with the real mbedTLS and a settings area in memory. A power cut can be placed at any
 * write. argv[1]: a folder for the file. */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
static char s_dir[300], s_file[330], s_tmp[340];
#define RLP_SF_DIR  s_dir
#define RLP_SF_PATH s_file
#define TMP_PATH    s_tmp
#ifdef _WIN32
#include <direct.h>
#define mkdir(path, mode) _mkdir(path)
#endif
#include "../firmware/core/storage_manager/settings_file.c"

static int s_failed;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); s_failed++; } } while (0)

/* ---- the settings area ---- */
typedef struct { char ns[16], key[16]; nvs_type_t type; size_t len; uint8_t d[900]; } item_t;
#define ITEMS 40
static item_t  s_nvs[ITEMS];
static char    s_open[4][16];
static int     s_writes, s_cut = -1, s_fail = -1, s_scrubs;
static bool    s_cut_after;
static jmp_buf s_dead;

static item_t *find(const char *ns, const char *key) {
    for (int i = 0; i < ITEMS; ++i) if (s_nvs[i].key[0] && !strcmp(s_nvs[i].ns, ns) && !strcmp(s_nvs[i].key, key)) return &s_nvs[i];
    return NULL;
}
esp_err_t nvs_open(const char *ns, int m, nvs_handle_t *h) {
    (void)m;
    for (int i = 1; i < 4; ++i) if (!s_open[i][0]) { strcpy(s_open[i], ns); *h = i; return ESP_OK; }
    printf("handles leak\n");
    exit(1);
}
void nvs_close(nvs_handle_t h) { s_open[h][0] = '\0'; }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
static esp_err_t fetch(nvs_handle_t h, const char *key, nvs_type_t t, void *o, size_t *n) {
    const item_t *it = find(s_open[h], key);
    if (!it || it->type != t) return ESP_ERR_NVS_NOT_FOUND;
    if (o && *n < it->len) return ESP_ERR_INVALID_SIZE;
    if (o) memcpy(o, it->d, it->len);
    *n = it->len;
    return ESP_OK;
}
static esp_err_t store(nvs_handle_t h, const char *key, nvs_type_t t, const void *v, size_t n) {
    const int w = s_writes++;
    if (w == s_fail) return ESP_FAIL;
    if (w == s_cut && !s_cut_after) longjmp(s_dead, 1);
    item_t *it = find(s_open[h], key);
    if (!v) {
        if (!it) return ESP_ERR_NVS_NOT_FOUND;
        memset(it, 0, sizeof(*it));
    } else {
        for (int i = 0; !it && i < ITEMS; ++i) if (!s_nvs[i].key[0]) it = &s_nvs[i];
        if (!it || n > sizeof(it->d)) { printf("area full\n"); exit(1); }
        strcpy(it->ns, s_open[h]);
        strcpy(it->key, key);
        it->type = t;
        it->len = n;
        memcpy(it->d, v, n);
    }
    if (w == s_cut) longjmp(s_dead, 1);
    return ESP_OK;
}
esp_err_t nvs_get_u8(nvs_handle_t h, const char *k, uint8_t *o) { size_t n = 1; return fetch(h, k, NVS_TYPE_U8, o, &n); }
esp_err_t nvs_get_u16(nvs_handle_t h, const char *k, uint16_t *o) { size_t n = 2; return fetch(h, k, NVS_TYPE_U16, o, &n); }
esp_err_t nvs_get_u32(nvs_handle_t h, const char *k, uint32_t *o) { size_t n = 4; return fetch(h, k, NVS_TYPE_U32, o, &n); }
esp_err_t nvs_get_str(nvs_handle_t h, const char *k, char *o, size_t *n) { return fetch(h, k, NVS_TYPE_STR, o, n); }
esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *o, size_t *n) { return fetch(h, k, NVS_TYPE_BLOB, o, n); }
esp_err_t nvs_set_u8(nvs_handle_t h, const char *k, uint8_t v) { return store(h, k, NVS_TYPE_U8, &v, 1); }
esp_err_t nvs_set_u16(nvs_handle_t h, const char *k, uint16_t v) { return store(h, k, NVS_TYPE_U16, &v, 2); }
esp_err_t nvs_set_u32(nvs_handle_t h, const char *k, uint32_t v) { return store(h, k, NVS_TYPE_U32, &v, 4); }
esp_err_t nvs_set_str(nvs_handle_t h, const char *k, const char *v) { return store(h, k, NVS_TYPE_STR, v, strlen(v) + 1U); }
esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *v, size_t n) { return store(h, k, NVS_TYPE_BLOB, v, n); }
esp_err_t nvs_erase_key(nvs_handle_t h, const char *k) { return store(h, k, NVS_TYPE_ANY, NULL, 0); }

struct nvs_opaque_iterator_t { int at; };
static int s_iterators;
esp_err_t nvs_entry_next(nvs_iterator_t *it) {
    while (++(*it)->at < ITEMS) if (s_nvs[(*it)->at].key[0]) return ESP_OK;
    free(*it); /* As in ESP-IDF */
    *it = NULL;
    s_iterators--;
    return ESP_ERR_NVS_NOT_FOUND;
}
esp_err_t nvs_entry_find(const char *part, const char *ns, nvs_type_t t, nvs_iterator_t *it) {
    CHECK(!strcmp(part, "nvs") && !ns && t == NVS_TYPE_ANY);
    *it = malloc(sizeof(**it));
    (*it)->at = -1;
    s_iterators++;
    return nvs_entry_next(it);
}
esp_err_t nvs_entry_info(nvs_iterator_t it, nvs_entry_info_t *o) {
    strcpy(o->namespace_name, s_nvs[it->at].ns);
    strcpy(o->key, s_nvs[it->at].key);
    o->type = s_nvs[it->at].type;
    return ESP_OK;
}
void nvs_release_iterator(nvs_iterator_t it) { if (it) { free(it); s_iterators--; } }

/* ---- the rest of the board ---- */
static rlp_config_t s_cfg;
rlp_config_t *rlp_cfg_get(void) { return &s_cfg; }
esp_err_t rlp_vault_random(void *o, size_t n) { for (size_t i = 0; i < n; ++i) ((uint8_t *)o)[i] = (uint8_t)rand(); return ESP_OK; }
void rlp_vault_scrub_later(void) { s_scrubs++; }
void rlp_destruct_make_fresh(void *d, size_t n) { memset(d, 0x55, n); }

static void put(const char *ns, const char *key, nvs_type_t t, const void *v, size_t n) {
    strcpy(s_open[3], ns);
    store(3, key, t, v, n);
    s_open[3][0] = '\0';
}
static bool is(const char *ns, const char *key, const void *v, size_t n) {
    const item_t *it = find(ns, key);
    return v ? it && it->len == n && memcmp(it->d, v, n) == 0 : !it;
}

static uint8_t s_key[16], s_other[16], s_blob[700];

static void board(uint32_t value, const char *net) {
    s_cut = s_fail = -1;
    memset(s_nvs, 0, sizeof(s_nvs));
    memset(s_open, 0, sizeof(s_open));
    rlp_cfg_set_defaults(&s_cfg);
    rlp_cfg_upsert_wifi(&s_cfg, net, "a password for it");
    s_cfg.touch_cal_valid = 1;
    s_cfg.touch_cal[0] = (uint16_t)value;
    rlp_cfg_seal(&s_cfg);
    const uint16_t half = 77;
    const uint8_t one = 1;
    put("rlp_cfg", "cfg_bin", NVS_TYPE_BLOB, &s_cfg, sizeof(s_cfg));
    put("rlp_cfg", "cfg_prev", NVS_TYPE_BLOB, &s_cfg, sizeof(s_cfg));
    put("rlp_sec", "ap_pass", NVS_TYPE_STR, net, strlen(net) + 1U);
    put("rlp_sec", "last_app", NVS_TYPE_STR, net, strlen(net) + 1U);
    put("rlp_sec", "pin_fails", NVS_TYPE_U8, &one, 1);
    put("rlp_tls", "cert", NVS_TYPE_BLOB, s_blob, sizeof(s_blob));
    put("rlp_tls", "half", NVS_TYPE_U16, &half, 2);
    put("seer_pref", "time_zone", NVS_TYPE_U32, &value, 4);
    put("seer_pref", "board", NVS_TYPE_U32, &value, 4);
    put("seer_dead", "state", NVS_TYPE_BLOB, s_blob, 80);
    put("seer_vault", "head", NVS_TYPE_BLOB, s_blob + 9, 100);
    put("rlp_sys", "boots", NVS_TYPE_U32, &value, 4);
}

static bool same(const item_t *a, const item_t *b) { /* The order may differ */
    for (int i = 0; i < ITEMS; ++i) {
        if (!a[i].key[0]) continue;
        bool found = false;
        for (int j = 0; j < ITEMS; ++j) found = found || memcmp(&a[i], &b[j], sizeof(a[i])) == 0;
        if (!found) return false;
    }
    return true;
}

static void check_restored(void) {
    const uint32_t old = 5, now = 9;
    const uint8_t fresh[80] = { 0 };
    uint8_t f[80];
    (void)fresh;
    memset(f, 0x55, sizeof(f));
    CHECK(is("seer_pref", "time_zone", &old, 4));
    CHECK(is("seer_pref", "board", &now, 4));       /* Belongs to the board */
    CHECK(is("rlp_sec", "last_app", "Second", 7));  /* Belongs to the app */
    CHECK(is("rlp_sys", "boots", &now, 4));
    CHECK(is("rlp_sec", "ap_pass", "First", 6));
    CHECK(is("rlp_cfg", "cfg_prev", NULL, 0));
    CHECK(is("rlp_sec", "pin_fails", NULL, 0));
    CHECK(is("seer_web", "extra", NULL, 0));        /* Newer than the backup */
    CHECK(is("seer_dead", "state", f, sizeof(f)));
    CHECK(is("rlp_tls", "cert", s_blob, sizeof(s_blob)));
    CHECK(is("seer_vault", "head", s_blob + 9, 100));
    CHECK(is("seer_sfile", "busy", NULL, 0));
    const item_t *c = find("rlp_cfg", "cfg_bin");
    CHECK(c && c->len == sizeof(rlp_config_t));
    if (c) {
        rlp_config_t r;
        memcpy(&r, c->d, sizeof(r));
        CHECK(rlp_cfg_validate(&r) && r.saved_net_count == 1U && !strcmp(r.saved_nets[0].ssid, "First"));
        CHECK(r.touch_cal[0] == 9U); /* The panel is that of this board */
    }
}

static void second(void) { /* Another state of the board, to be replaced */
    board(9, "Second");
    put("seer_web", "extra", NVS_TYPE_STR, "x", 2);
}

int main(int argc, char **argv) {
    snprintf(s_dir, sizeof(s_dir), "%s/sf", argc > 1 ? argv[1] : ".");
    snprintf(s_file, sizeof(s_file), "%s/settings.bak", s_dir);
    snprintf(s_tmp, sizeof(s_tmp), "%s.part", s_file);
    unlink(s_file);
    for (size_t i = 0; i < sizeof(s_blob); ++i) s_blob[i] = (uint8_t)(i * 13U + 5U);
    memset(s_key, 0x21, sizeof(s_key));
    memset(s_other, 0x22, sizeof(s_other));

    board(5, "First");
    CHECK(!rlp_sf_there());
    CHECK(rlp_sf_check(s_key) == ESP_ERR_NOT_FOUND);
    CHECK(rlp_sf_save(s_key) == ESP_OK && rlp_sf_there());
    CHECK(rlp_sf_check(s_key) == ESP_OK);
    CHECK(rlp_sf_check(s_other) == ESP_ERR_INVALID_STATE);
    static uint8_t raw[20000];
    FILE *f = fopen(s_file, "rb");
    const size_t n = fread(raw, 1, sizeof(raw), f);
    fclose(f);
    for (size_t i = 0; i + 5U < n; ++i) CHECK(memcmp(raw + i, "First", 5) != 0); /* Nothing readable */

    second();
    const int before = s_writes;
    CHECK(rlp_sf_restore(s_key) == ESP_OK);
    const int writes = s_writes - before;
    check_restored();
    CHECK(s_scrubs == 1);

    /* The power fails at each write, before or after it */
    static int cut, after; /* Not in registers: longjmp comes back here */
    for (cut = 0; cut < writes; ++cut) for (after = 0; after < 2; ++after) {
        second();
        static item_t was[ITEMS];
        memcpy(was, s_nvs, sizeof(was));
        s_writes = 0;
        s_cut = cut;
        s_cut_after = after;
        if (setjmp(s_dead) == 0) { rlp_sf_restore(s_key); CHECK(!"no cut"); }
        s_cut = -1;
        memset(s_open, 0, sizeof(s_open));
        const uint32_t now = 9;
        if (rlp_sf_clean_cut()) {
            CHECK(is("rlp_sec", "ap_pass", NULL, 0) && is("rlp_cfg", "cfg_bin", NULL, 0) && is("seer_vault", "head", NULL, 0));
            CHECK(is("seer_pref", "board", &now, 4) && is("rlp_sec", "last_app", "Second", 7));
            CHECK(!rlp_sf_clean_cut());
            CHECK(rlp_sf_restore(s_key) == ESP_OK); /* Again from the card */
            check_restored();
        } else if (cut == 0) {
            CHECK(memcmp(was, s_nvs, sizeof(was)) == 0);
        } else {
            CHECK(cut == writes - 1 && after);
            check_restored();
        }
    }
    s_iterators = 0; /* Those of the runs that were cut */

    /* A write fails: the old settings come back */
    for (int bad = 0; bad < writes - 3; ++bad) { /* Two entries fewer to remove, and the last one is the mark */
        second();
        static item_t was[ITEMS];
        memcpy(was, s_nvs, sizeof(was));
        put("rlp_cfg", "cfg_prev", NVS_TYPE_ANY, NULL, 0);
        put("rlp_sec", "pin_fails", NVS_TYPE_ANY, NULL, 0);
        memcpy(was, s_nvs, sizeof(was));
        s_writes = 0;
        s_fail = bad;
        CHECK(rlp_sf_restore(s_key) != ESP_OK);
        CHECK(same(was, s_nvs) && same(s_nvs, was));
    }
    CHECK(s_iterators == 0);

    /* Damaged, cut off, and with a wrong inside */
    second();
    for (size_t at = 0; at < n; at += 97) {
        raw[at] ^= 4U;
        f = fopen(s_file, "wb");
        fwrite(raw, 1, n, f);
        fclose(f);
        raw[at] ^= 4U;
        CHECK(rlp_sf_check(s_key) != ESP_OK);
    }
    f = fopen(s_file, "wb");
    fwrite(raw, 1, n / 2U, f);
    fclose(f);
    CHECK(rlp_sf_restore(s_key) != ESP_OK && is("rlp_sec", "ap_pass", "Second", 7));
    uint32_t need;
    mem_t m;
    CHECK(collect(&m) == ESP_OK && look_through(&m, &need) == ESP_OK && need > 20U);
    for (size_t l = 5; l < m.n; l += 7) { /* Cut anywhere: refused, or exactly between two entries */
        const mem_t s = { m.d, l };
        const esp_err_t e = look_through(&s, &need);
        CHECK(e == ESP_OK || e == ESP_ERR_INVALID_CRC);
    }
    m.d[3] = '2';
    CHECK(look_through(&m, &need) == ESP_ERR_INVALID_VERSION);
    m.d[3] = '1';
    memcpy(m.d + 4, "other_ns", 9);
    CHECK(look_through(&m, &need) == ESP_ERR_INVALID_CRC);
    drop(&m);

    unlink(s_file);
    printf("settings file: %d failed\n", s_failed);
    return s_failed != 0;
}
