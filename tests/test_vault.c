/* The vault on the PC with the real mbedTLS. Flash is a small table that keeps its content over a
 * "restart". A power cut can be placed before or after any write. */
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../firmware/core/vault/vault.c"
#include "../firmware/core/vault/vault_plain.c"

static int s_failed;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); s_failed++; } } while (0)

/* ---- the board ---- */
typedef struct { char ns[16], key[16]; int type; size_t len; uint8_t data[1200]; } item_t;
enum { T_BLOB = 1, T_STR, T_U8 };
#define ITEMS 48
static item_t  s_nvs[ITEMS];
static char    s_open_ns[8][16];
static int     s_writes, s_cut = -1;  /* Power fails at this write */
static bool    s_cut_after;           /* False: just before it, true: just after it */
static jmp_buf s_dead;
static int64_t s_now;
static int     s_fail_write = -1;     /* This write reports an error and does nothing */
static int     s_flip_write = -1;     /* This write reports success, but the flash holds something else */

int64_t esp_timer_get_time(void) { return s_now; }
void esp_fill_random(void *b, size_t n) { for (size_t i = 0; i < n; ++i) ((uint8_t *)b)[i] = (uint8_t)rand(); }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { static int m; m = 0; return &m; }
void xSemaphoreTake(SemaphoreHandle_t s, int w) { (void)w; if ((*s)++) { printf("DEADLOCK\n"); exit(1); } }
void xSemaphoreGive(SemaphoreHandle_t s) { (*s)--; }
static char s_log[8192];
void rlp_log_event(int l, const char *t, const char *f, ...) {
    (void)l; (void)t;
    va_list ap;
    va_start(ap, f);
    size_t n = strlen(s_log);
    if (n > sizeof(s_log) - 300U) n = 0;
    vsnprintf(s_log + n, sizeof(s_log) - n, f, ap);
    va_end(ap);
}

static item_t *find(const char *ns, const char *key) {
    for (int i = 0; i < ITEMS; ++i) {
        if (s_nvs[i].type && !strcmp(s_nvs[i].ns, ns) && !strcmp(s_nvs[i].key, key)) return &s_nvs[i];
    }
    return NULL;
}
static bool ns_there(const char *ns) {
    for (int i = 0; i < ITEMS; ++i) if (s_nvs[i].type && !strcmp(s_nvs[i].ns, ns)) return true;
    return false;
}
esp_err_t nvs_open(const char *ns, int m, nvs_handle_t *h) {
    if (m == NVS_READONLY && !ns_there(ns)) return ESP_ERR_NVS_NOT_FOUND;
    for (int i = 1; i < 8; ++i) if (!s_open_ns[i][0]) { strcpy(s_open_ns[i], ns); *h = i; return ESP_OK; }
    printf("handles leak\n");
    exit(1);
}
void nvs_close(nvs_handle_t h) { s_open_ns[h][0] = '\0'; }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }

static esp_err_t change(nvs_handle_t h, const char *key, int type, const void *v, size_t n) {
    const int w = s_writes++;
    if (w == s_fail_write) return ESP_FAIL;
    if (w == s_cut && !s_cut_after) longjmp(s_dead, 1);
    item_t *it = find(s_open_ns[h], key);
    if (type) {
        for (int i = 0; !it && i < ITEMS; ++i) if (!s_nvs[i].type) it = &s_nvs[i];
        if (!it || n > sizeof(it->data)) { printf("table full\n"); exit(1); }
        strcpy(it->ns, s_open_ns[h]);
        strcpy(it->key, key);
        it->type = type;
        it->len = n;
        memcpy(it->data, v, n);
        if (w == s_flip_write && type != T_U8) it->data[n / 2U] ^= 1U;
    } else if (it) {
        memset(it, 0, sizeof(*it));
    }
    if (w == s_cut) longjmp(s_dead, 1);
    return ESP_OK;
}
static esp_err_t fetch(nvs_handle_t h, const char *key, int type, void *o, size_t *n) {
    item_t *it = find(s_open_ns[h], key);
    if (!it || it->type != type) return ESP_ERR_NVS_NOT_FOUND;
    if (o && *n < it->len) return ESP_ERR_INVALID_SIZE;
    if (o) memcpy(o, it->data, it->len);
    *n = it->len;
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *o, size_t *n) { return fetch(h, k, T_BLOB, o, n); }
esp_err_t nvs_get_str(nvs_handle_t h, const char *k, char *o, size_t *n) { return fetch(h, k, T_STR, o, n); }
esp_err_t nvs_get_u8(nvs_handle_t h, const char *k, unsigned char *o) { size_t n = 1; return fetch(h, k, T_U8, o, &n); }
esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *v, size_t n) { return change(h, k, T_BLOB, v, n); }
esp_err_t nvs_set_str(nvs_handle_t h, const char *k, const char *v) { return change(h, k, T_STR, v, strlen(v) + 1U); }
esp_err_t nvs_set_u8(nvs_handle_t h, const char *k, unsigned char v) { return change(h, k, T_U8, &v, 1); }
esp_err_t nvs_erase_key(nvs_handle_t h, const char *k) {
    return find(s_open_ns[h], k) ? change(h, k, 0, NULL, 0) : ESP_ERR_NVS_NOT_FOUND;
}

/* ---- helpers ---- */
#define PASS  "copper lantern mosaic harbor thistle"
#define PASS2 "velvet orbit cactus napkin glacier"
#define WIFI1 "Test-Wifi-Password-1"
#define WIFI2 "second network secret"
#define APPW  "hotspotPass9"
#define TOKEN "test_token_0123456789abcdef"
#define PIN   "48151623"

static bool restart(void) { /* RAM is lost, flash stays */
    s_lock = NULL;
    s_on = s_open = false;
    s_bad = 0;
    s_wait_until = 0;
    s_now = 1000;
    memset(s_key, 0, sizeof(s_key));
    memset(s_open_ns, 0, sizeof(s_open_ns));
    uint8_t seed[RLP_VAULT_SEED_LEN]; /* As much as the board gives */
    esp_fill_random(seed, sizeof(seed));
    CHECK(rlp_vault_rng_seed(seed, sizeof(seed)) == ESP_OK);
    bool scrub = false;
    CHECK(rlp_vault_load(&scrub) == ESP_OK);
    return scrub;
}
static void put_plain(const char *ns, const char *key, int type, const void *v, size_t n) {
    strcpy(s_open_ns[7], ns);
    change(7, key, type, v, n);
    s_open_ns[7][0] = '\0';
}
static uint8_t s_mac[16], s_tls[121], s_vpn[268], s_rel[104];

static void fresh(void) { /* A board in use, vault off */
    s_cut = s_fail_write = -1;
    memset(s_nvs, 0, sizeof(s_nvs));
    memset(s_open_ns, 0, sizeof(s_open_ns));
    rlp_config_t c;
    rlp_cfg_set_defaults(&c);
    rlp_cfg_upsert_wifi(&c, "Old", "an older password");
    strcpy(c.repo_owner, "somebody");
    rlp_cfg_seal(&c);
    put_plain("rlp_cfg", "cfg_prev", T_BLOB, &c, sizeof(c));
    rlp_cfg_remove_wifi(&c, "Old");
    rlp_cfg_upsert_wifi(&c, "Home", WIFI1);
    rlp_cfg_upsert_wifi(&c, "Work", WIFI2);
    c.brightness = 77;
    rlp_cfg_seal(&c);
    CHECK(rlp_cfg_validate(&c));
    put_plain("rlp_cfg", "cfg_bin", T_BLOB, &c, sizeof(c));
    put_plain("rlp_sec", "ap_name", T_STR, "OverSeer-abcd", 14);
    put_plain("rlp_sec", "ap_pass", T_STR, APPW, sizeof(APPW));
    put_plain("rlp_sec", "gh_pat", T_STR, TOKEN, sizeof(TOKEN));
    put_plain("rlp_sec", "web_pin", T_STR, PIN, sizeof(PIN));
    put_plain("rlp_sec", "last_app", T_STR, "Marauder", 9);
    for (size_t i = 0; i < sizeof(s_mac); ++i) s_mac[i] = (uint8_t)(0xA0U + i);
    for (size_t i = 0; i < sizeof(s_tls); ++i) s_tls[i] = (uint8_t)(i * 7U + 3U);
    put_plain("rlp_sec", "mac_key", T_BLOB, s_mac, sizeof(s_mac));
    for (size_t i = 0; i < sizeof(s_vpn); ++i) s_vpn[i] = (uint8_t)(i * 5U + 9U);
    put_plain("rlp_sec", "vpn", T_BLOB, s_vpn, sizeof(s_vpn));
    for (size_t i = 0; i < sizeof(s_rel); ++i) s_rel[i] = (uint8_t)(i * 11U + 2U);
    put_plain("rlp_sec", "relay", T_BLOB, s_rel, sizeof(s_rel));
    put_plain("rlp_tls", "key", T_BLOB, s_tls, sizeof(s_tls));
    put_plain("rlp_tls", "cert", T_BLOB, "public", 6);
    put_plain("seer_web", "keep", T_BLOB, "session-token-value", 19);
    restart();
}
static bool in_flash(const void *what, size_t n) {
    const uint8_t *p = (const uint8_t *)s_nvs;
    for (size_t i = 0; i + n <= sizeof(s_nvs); ++i) if (p[i] == *(const uint8_t *)what && !memcmp(p + i, what, n)) return true;
    return false;
}
static bool any_plain(void) {
    return in_flash(WIFI1, 20) || in_flash(WIFI2, 21) || in_flash("an older password", 17) || in_flash(APPW, 12) ||
           in_flash(TOKEN, 27) || in_flash(PIN, 8) || in_flash(s_mac, 16) || in_flash(s_tls, 32) || in_flash(s_vpn, 32) || in_flash(s_rel, 32) ||
           in_flash("session-token", 13) || in_flash("Home", 4) || in_flash("OverSeer-abcd", 13);
}
/* What the launcher sees, from the vault or from the plaintext. */
static bool all_there(bool vault) {
    uint8_t b[RLP_SECRET_MAX];
    bool ok = true;
    for (int i = 0; i < RLP_SECRET_COUNT; ++i) {
        size_t n = sizeof(b);
        memset(b, 0, sizeof(b));
        if ((vault ? rlp_vault_get((rlp_secret_t)i, b, &n) : rlp_plain_read((rlp_secret_t)i, b, &n)) != ESP_OK) return false;
        const rlp_secret_nets_t *w = (const void *)b;
        const rlp_secret_ap_t *a = (const void *)b;
        switch (i) {
            case RLP_SECRET_NETS: ok &= w->count == 2 && !strcmp(w->nets[0].ssid, "Home") && !strcmp(w->nets[0].password, WIFI1) &&
                                        !strcmp(w->nets[1].password, WIFI2); break;
            case RLP_SECRET_AP:   ok &= !strcmp(a->name, "OverSeer-abcd") && !strcmp(a->pass, APPW); break;
            case RLP_SECRET_PAT:  ok &= !strcmp((char *)b, TOKEN); break;
            case RLP_SECRET_PIN:  ok &= !strcmp((char *)b, PIN); break;
            case RLP_SECRET_MAC:  ok &= n == 16U && !memcmp(b, s_mac, n); break;
            case RLP_SECRET_RELAY: ok &= n == sizeof(s_rel) && !memcmp(b, s_rel, n); break;
            case RLP_SECRET_VPN:  ok &= n == sizeof(s_vpn) && !memcmp(b, s_vpn, n); break;
            default:              ok &= n == sizeof(s_tls) && !memcmp(b, s_tls, n); break;
        }
    }
    return ok;
}
static bool settings_kept(void) {
    rlp_config_t c;
    return read_cfg(CFG_KEY, &c) == ESP_OK && c.brightness == 77 && !strcmp(c.repo_owner, "somebody") &&
           find("rlp_sec", "last_app") && find("rlp_tls", "cert");
}

/* ---- tests ---- */
static void test_pass(void) {
    CHECK(rlp_vault_pass_ok(PASS) && rlp_vault_pass_ok(PASS2));
    CHECK(!rlp_vault_pass_ok(NULL) && !rlp_vault_pass_ok("") && !rlp_vault_pass_ok("short words"));
    CHECK(!rlp_vault_pass_ok("12345678901234567890") && !rlp_vault_pass_ok("1234 5678 9012 3456 7890"));
    CHECK(!rlp_vault_pass_ok("aaaaaaaaaaaaaaaaaaaa") && !rlp_vault_pass_ok("abababababababababab"));
    char l[RLP_VAULT_PASS_MAX + 2U];
    for (size_t i = 0; i < sizeof(l); ++i) l[i] = (char)('a' + i % 26U);
    l[RLP_VAULT_PASS_MAX + 1U] = '\0';
    CHECK(!rlp_vault_pass_ok(l));
    l[RLP_VAULT_PASS_MAX] = '\0';
    CHECK(rlp_vault_pass_ok(l));
}

static void test_life(void) {
    fresh();
    uint8_t b[RLP_SECRET_MAX];
    size_t n = sizeof(b);
    CHECK(!rlp_vault_on() && !rlp_vault_locked());
    CHECK(rlp_vault_unlock(PASS) == ESP_ERR_NOT_FOUND);
    CHECK(rlp_vault_get(RLP_SECRET_PIN, b, &n) == ESP_ERR_INVALID_STATE);
    CHECK(rlp_vault_turn_on("too short", 0) == ESP_ERR_INVALID_ARG);
    CHECK(rlp_vault_turn_on("123456789012345678901234", 0) == ESP_ERR_INVALID_ARG);
    CHECK(!find("seer_vault", "head"));
    CHECK(rlp_vault_turn_on(PASS, 1) == ESP_OK);
    CHECK(((head_t *)find("seer_vault", "head")->data)->rounds == RLP_VAULT_ROUNDS_MIN);
    CHECK(any_plain()); /* Goes at the next start */

    CHECK(restart()); /* true: old entries must be overwritten */
    CHECK(!any_plain() && settings_kept());
    CHECK(rlp_vault_on() && rlp_vault_locked());
    CHECK(rlp_vault_turn_on(PASS, 0) == ESP_ERR_INVALID_STATE);
    /* Locked: no reading, no writing, nothing is replaced */
    item_t before[ITEMS];
    memcpy(before, s_nvs, sizeof(before));
    n = sizeof(b);
    memset(b, 0, sizeof(b));
    for (int i = 0; i < RLP_SECRET_COUNT; ++i) {
        n = sizeof(b);
        CHECK(rlp_vault_get((rlp_secret_t)i, b, &n) == ESP_ERR_INVALID_STATE);
        CHECK(rlp_vault_set((rlp_secret_t)i, b, 16) == ESP_ERR_INVALID_STATE);
        CHECK(rlp_vault_del((rlp_secret_t)i) == ESP_ERR_INVALID_STATE);
    }
    CHECK(!memcmp(before, s_nvs, sizeof(before)));

    CHECK(rlp_vault_unlock(PASS2) == ESP_ERR_INVALID_CRC && rlp_vault_locked());
    CHECK(rlp_vault_unlock(PASS) == ESP_OK && !rlp_vault_locked() && all_there(true));
    CHECK(rlp_vault_scrub_done() == ESP_OK && !restart() && rlp_vault_locked());

    /* The passphrase, the keys and the secrets are in no log */
    CHECK(!strstr(s_log, "copper") && !strstr(s_log, WIFI1) && !strstr(s_log, TOKEN) && !strstr(s_log, PIN));

    /* Off again */
    CHECK(rlp_vault_turn_off(PASS2) == ESP_ERR_INVALID_CRC && rlp_vault_on() && !any_plain());
    CHECK(rlp_vault_turn_off(PASS) == ESP_OK && !rlp_vault_on() && all_there(false) && settings_kept());
    for (int i = 0; i < ITEMS; ++i) {
        CHECK(!s_nvs[i].type || strcmp(s_nvs[i].ns, "seer_vault") || !strcmp(s_nvs[i].key, "scrub"));
    }
    restart();
    CHECK(!rlp_vault_on() && all_there(false));

    /* After forgetting the key in RAM it is locked and the key is gone */
    CHECK(rlp_vault_turn_on(PASS, 0) == ESP_OK);
    restart();
    CHECK(rlp_vault_unlock(PASS) == ESP_OK);
    rlp_vault_forget();
    static const uint8_t kZero[KEY_LEN];
    CHECK(rlp_vault_locked() && !memcmp(s_key, kZero, sizeof(s_key)));
}

static void test_file_key(void) {
    uint8_t a[16], b[16];
    static const uint8_t kZero[16];
    fresh();
    CHECK(rlp_vault_file_key(a, true) == ESP_ERR_INVALID_STATE); /* Off */
    CHECK(rlp_vault_turn_on(PASS, 0) == ESP_OK);
    restart();
    CHECK(rlp_vault_file_key(a, true) == ESP_ERR_INVALID_STATE && !find("seer_vault", "files")); /* Locked */
    CHECK(rlp_vault_unlock(PASS) == ESP_OK);
    CHECK(rlp_vault_file_key(a, false) == ESP_ERR_NOT_FOUND && !find("seer_vault", "files"));
    CHECK(rlp_vault_file_key(a, true) == ESP_OK && memcmp(a, kZero, 16));
    CHECK(rlp_vault_file_key(b, true) == ESP_OK && !memcmp(a, b, 16)); /* The same from then on */
    CHECK(!in_flash(a, 16));
    CHECK(rlp_vault_change(PASS, PASS2, 0) == ESP_OK);
    restart();
    CHECK(rlp_vault_unlock(PASS2) == ESP_OK && rlp_vault_file_key(b, false) == ESP_OK && !memcmp(a, b, 16));
    /* A damaged key is never replaced without being asked */
    find("seer_vault", "files")->data[30] ^= 1U;
    CHECK(rlp_vault_file_key(b, true) == ESP_ERR_INVALID_CRC && !memcmp(b, kZero, 16));
    CHECK(rlp_vault_set(RLP_SECRET_FILES, a, 16) == ESP_OK && rlp_vault_file_key(b, false) == ESP_OK && !memcmp(a, b, 16));
    /* Off: gone, and never plaintext */
    CHECK(rlp_vault_turn_off(PASS2) == ESP_OK && !find("seer_vault", "files") && !in_flash(a, 16) && all_there(false));
    /* The key cannot be written: no key at all */
    CHECK(rlp_vault_turn_on(PASS, 0) == ESP_OK);
    restart();
    CHECK(rlp_vault_unlock(PASS) == ESP_OK);
    s_writes = 0;
    s_fail_write = 0;
    CHECK(rlp_vault_file_key(b, true) != ESP_OK && !memcmp(b, kZero, 16));
    s_fail_write = -1;
}

static void test_tamper(void) {
    fresh();
    CHECK(rlp_vault_turn_on(PASS, 0) == ESP_OK);
    restart();
    CHECK(rlp_vault_unlock(PASS) == ESP_OK);
    uint8_t b[RLP_SECRET_MAX];
    size_t n;
    /* Every byte of a record counts */
    item_t *pin = find("seer_vault", "pin");
    for (size_t i = 0; i < pin->len; ++i) {
        pin->data[i] ^= 0x10U;
        n = sizeof(b);
        CHECK(rlp_vault_get(RLP_SECRET_PIN, b, &n) == ESP_ERR_INVALID_CRC);
        pin->data[i] ^= 0x10U;
    }
    n = sizeof(b);
    CHECK(rlp_vault_get(RLP_SECRET_PIN, b, &n) == ESP_OK);
    pin->len--;
    n = sizeof(b);
    CHECK(rlp_vault_get(RLP_SECRET_PIN, b, &n) == ESP_ERR_INVALID_CRC);
    pin->len++;
    /* Two records change places */
    item_t *pat = find("seer_vault", "pat");
    strcpy(pin->key, "pat");
    strcpy(pat->key, "pin");
    n = sizeof(b);
    CHECK(rlp_vault_get(RLP_SECRET_PIN, b, &n) == ESP_ERR_INVALID_CRC);
    n = sizeof(b);
    CHECK(rlp_vault_get(RLP_SECRET_PAT, b, &n) == ESP_ERR_INVALID_CRC);
    strcpy(pin->key, "pin");
    strcpy(pat->key, "pat");
    CHECK(all_there(true));
    /* The head: no byte may change. Fewer rounds do not open it either. */
    item_t *head = find("seer_vault", "head");
    for (size_t i = 0; i < head->len; i += 5U) {
        head->data[i] ^= 1U;
        s_bad = 0;
        s_wait_until = 0;
        CHECK(rlp_vault_unlock(PASS) != ESP_OK);
        head->data[i] ^= 1U;
    }
    s_bad = 0;
    s_wait_until = 0;
    CHECK(rlp_vault_unlock(PASS) == ESP_OK);
}

static int cmp_nonce(const void *a, const void *b) { return memcmp(a, b, NONCE_LEN); }

static void test_nonces(void) {
    fresh();
    CHECK(rlp_vault_turn_on(PASS, 0) == ESP_OK);
    restart();
    CHECK(rlp_vault_unlock(PASS) == ESP_OK);
    enum { N = 3000 };
    static uint8_t seen[N][NONCE_LEN];
    char v[RLP_SECRET_PIN_LEN];
    for (int i = 0; i < N; ++i) {
        memset(v, 0, sizeof(v));
        snprintf(v, sizeof(v), "%06d", i & 1); /* The same values again and again */
        CHECK(rlp_vault_set(RLP_SECRET_PIN, v, sizeof(v)) == ESP_OK);
        memcpy(seen[i], ((rec_t *)find("seer_vault", "pin")->data)->nonce, NONCE_LEN);
    }
    qsort(seen, N, NONCE_LEN, cmp_nonce);
    for (int i = 1; i < N; ++i) CHECK(memcmp(seen[i - 1], seen[i], NONCE_LEN) != 0);
    /* The same value again: nothing is written, so the flash does not wear */
    const int w = s_writes;
    CHECK(rlp_vault_set(RLP_SECRET_PIN, v, sizeof(v)) == ESP_OK && s_writes == w);
    CHECK(rlp_vault_del(RLP_SECRET_PIN) == ESP_OK);
    size_t n = sizeof(v);
    CHECK(rlp_vault_get(RLP_SECRET_PIN, v, &n) == ESP_ERR_NOT_FOUND);
    /* No good seed, no random bytes */
    rlp_vault_forget();
    CHECK(rlp_vault_random(v, sizeof(v)) == ESP_ERR_INVALID_STATE);
}

static void test_change(void) {
    fresh();
    CHECK(rlp_vault_turn_on(PASS, 0) == ESP_OK);
    restart();
    rlp_vault_scrub_done();
    item_t rec = *find("seer_vault", "nets"), head = *find("seer_vault", "head");
    CHECK(rlp_vault_change(PASS2, PASS2, 0) == ESP_ERR_INVALID_CRC);
    CHECK(rlp_vault_change(PASS, "1234567890123456789", 0) == ESP_ERR_INVALID_ARG);
    CHECK(rlp_vault_change(PASS, PASS2, 0) == ESP_OK);
    CHECK(!memcmp(&rec, find("seer_vault", "nets"), sizeof(rec))); /* Records stay as they are */
    const head_t *a = (void *)head.data, *b = (void *)find("seer_vault", "head")->data;
    CHECK(memcmp(a->salt, b->salt, 16) && memcmp(a->nonce, b->nonce, NONCE_LEN) && memcmp(a->key, b->key, KEY_LEN));
    CHECK(restart()); /* The old head must be overwritten in flash */
    CHECK(rlp_vault_unlock(PASS) == ESP_ERR_INVALID_CRC);
    CHECK(rlp_vault_unlock(PASS2) == ESP_OK && all_there(true));
}

static void test_tries(void) {
    fresh();
    CHECK(rlp_vault_turn_on(PASS, 0) == ESP_OK);
    restart();
    CHECK(rlp_vault_unlock("nope") == ESP_ERR_INVALID_ARG && !find("seer_vault", "bad")); /* Not counted */
    for (int i = 0; i < 4; ++i) CHECK(rlp_vault_unlock(PASS2) == ESP_ERR_INVALID_CRC && rlp_vault_wait_s() == 0U);
    CHECK(rlp_vault_unlock(PASS2) == ESP_ERR_INVALID_CRC && rlp_vault_wait_s() == 60U);
    CHECK(rlp_vault_unlock(PASS) == ESP_ERR_INVALID_STATE);
    s_now += 30000000;
    restart(); /* Does not shorten the wait */
    CHECK(rlp_vault_wait_s() == 60U && rlp_vault_unlock(PASS) == ESP_ERR_INVALID_STATE);
    s_now += 61000000;
    CHECK(rlp_vault_unlock(PASS2) == ESP_ERR_INVALID_CRC && rlp_vault_wait_s() == 120U);
    /* Power cut during the check: the try has been counted */
    s_now += 121000000;
    s_writes = 0;
    s_cut = 0;
    s_cut_after = true;
    if (setjmp(s_dead) == 0) rlp_vault_unlock(PASS2);
    s_cut = -1;
    restart();
    CHECK(s_bad == 7U && rlp_vault_wait_s() == 240U);
    /* The try cannot be saved: no check at all */
    s_now += 241000000;
    s_writes = 0;
    s_fail_write = 0;
    CHECK(rlp_vault_unlock(PASS) == ESP_FAIL && rlp_vault_locked());
    s_fail_write = -1;
    CHECK(rlp_vault_unlock(PASS) == ESP_OK);
    restart();
    CHECK(s_bad == 0U && rlp_vault_wait_s() == 0U);
}

/* After a cut the board starts, and that start may lose power, too. */
static bool start_with_cut(int cut, bool after) {
    s_writes = 0;
    s_cut = cut;
    s_cut_after = after;
    if (setjmp(s_dead) == 0) {
        restart();
        s_cut = -1;
        return false;
    }
    s_cut = -1;
    return true;
}

typedef enum { OP_ON, OP_OFF, OP_CHANGE } op_t;
static esp_err_t run(op_t op) {
    return op == OP_ON ? rlp_vault_turn_on(PASS, 0) : op == OP_OFF ? rlp_vault_turn_off(PASS) : rlp_vault_change(PASS, PASS2, 0);
}

static void verify(op_t op, int cut) {
    if (!rlp_vault_on()) {
        if (op == OP_CHANGE || !all_there(false)) { printf("FAIL op %d cut %d: plaintext lost\n", op, cut); s_failed++; }
        if (find("seer_vault", "head")) { printf("FAIL op %d cut %d: old records stay\n", op, cut); s_failed++; }
    } else {
        if (any_plain()) { printf("FAIL op %d cut %d: plaintext stays\n", op, cut); s_failed++; }
        s_bad = 0;
        s_wait_until = 0;
        esp_err_t e = rlp_vault_unlock(PASS);
        if (e != ESP_OK && op == OP_CHANGE) e = rlp_vault_unlock(PASS2);
        if (e != ESP_OK || !all_there(true)) { printf("FAIL op %d cut %d: vault lost\n", op, cut); s_failed++; }
    }
    if (!settings_kept()) { printf("FAIL op %d cut %d: settings lost\n", op, cut); s_failed++; }
}

static void test_cuts(op_t op) {
    fresh();
    if (op != OP_ON) {
        CHECK(run(OP_ON) == ESP_OK);
        restart();
        rlp_vault_scrub_done();
    }
    item_t *base = malloc(sizeof(s_nvs)), *mid = malloc(sizeof(s_nvs));
    memcpy(base, s_nvs, sizeof(s_nvs));
    int steps = 0, starts = 0;
    for (int after = 0; after < 2; ++after) {
        for (volatile int cut = 0;; ++cut) {
            memcpy(s_nvs, base, sizeof(s_nvs));
            restart();
            s_writes = 0;
            s_cut = cut;
            s_cut_after = after != 0;
            volatile bool cut_done = false;
            if (setjmp(s_dead) == 0) CHECK(run(op) == ESP_OK);
            else cut_done = true;
            s_cut = -1;
            memcpy(mid, s_nvs, sizeof(s_nvs));
            /* The next start loses power at each of its writes, then starts again. */
            for (int c2 = 0;; ++c2) {
                memcpy(s_nvs, mid, sizeof(s_nvs));
                const bool again = start_with_cut(c2, after != 0);
                if (again) restart();
                verify(op, cut);
                starts++;
                if (!again) break;
            }
            steps++;
            if (!cut_done) break;
        }
    }
    /* A write that fails without a power cut */
    for (int f = 0;; ++f) {
        memcpy(s_nvs, base, sizeof(s_nvs));
        restart();
        s_writes = 0;
        s_fail_write = f;
        const esp_err_t e = run(op);
        const bool hit = s_writes > f;
        s_fail_write = -1;
        if (e != ESP_OK && op == OP_ON) CHECK(!rlp_vault_on() && all_there(false));
        restart();
        verify(op, 1000 + f);
        if (!hit) break;
    }
    /* Flash that takes a wrong value without an error: reading back must notice it */
    for (int f = 0;; ++f) {
        memcpy(s_nvs, base, sizeof(s_nvs));
        restart();
        s_writes = 0;
        s_flip_write = f;
        run(op);
        const bool hit = s_writes > f;
        s_flip_write = -1;
        restart();
        bool ok = !rlp_vault_on() && op != OP_CHANGE && all_there(false);
        if (rlp_vault_on()) {
            ok = (rlp_vault_unlock(PASS) == ESP_OK || (op == OP_CHANGE && rlp_vault_unlock(PASS2) == ESP_OK)) && all_there(true);
        }
        if (!ok) { printf("FAIL op %d wrong write %d: secrets lost\n", op, f); s_failed++; }
        if (!hit) break;
    }
    printf("  op %d: %d cuts, %d starts\n", op, steps, starts);
    free(base);
    free(mid);
}

/* An older launcher ran for a while with the vault on. */
static void test_old_launcher(void) {
    fresh();
    CHECK(rlp_vault_turn_on(PASS, 0) == ESP_OK);
    restart();
    rlp_vault_scrub_done();
    put_plain("rlp_sec", "ap_pass", T_STR, "newRandom1", 11);
    rlp_config_v3_t o;
    memset(&o, 0, sizeof(o));
    put_plain("rlp_cfg", "cfg_prev", T_BLOB, &o, sizeof(o)); /* Unknown content */
    CHECK(restart() && !in_flash("newRandom1", 10) && !find("rlp_cfg", "cfg_prev"));
    CHECK(rlp_vault_unlock(PASS) == ESP_OK && all_there(true) && settings_kept());
}

/* A new board without any secret */
static void test_empty(void) {
    s_cut = s_fail_write = -1;
    memset(s_nvs, 0, sizeof(s_nvs));
    restart();
    CHECK(!rlp_vault_on() && s_nvs[0].type == 0);
    CHECK(rlp_vault_turn_on(PASS, 0) == ESP_OK);
    restart();
    CHECK(rlp_vault_unlock(PASS) == ESP_OK);
    uint8_t b[RLP_SECRET_MAX];
    size_t n = sizeof(b);
    CHECK(rlp_vault_get(RLP_SECRET_NETS, b, &n) == ESP_ERR_NOT_FOUND);
    CHECK(rlp_vault_turn_off(PASS) == ESP_OK);
}

/* An argument runs one part only, so that the parts can run at the same time. */
/* Vault off, a network was forgotten: the next start cleans, once. */
static void test_scrub_later(void) {
    s_cut = s_fail_write = -1;
    memset(s_nvs, 0, sizeof(s_nvs));
    CHECK(!restart());
    rlp_vault_scrub_later();
    rlp_vault_scrub_later();
    CHECK(!rlp_vault_on() && restart() && !rlp_vault_on() && !rlp_vault_locked());
    CHECK(rlp_vault_scrub_done() == ESP_OK && !restart());
}

int main(int argc, char **argv) {
    const int part = argc > 1 ? atoi(argv[1]) : -1;
    srand(1);
    if (part < 0 || part == 0) {
        test_pass();
        test_life();
        test_file_key();
        test_tamper();
        test_nonces();
        test_change();
        test_tries();
        test_old_launcher();
        test_empty();
        test_scrub_later();
    }
    if (part < 0 || part == 1) test_cuts(OP_ON);
    if (part < 0 || part == 2) test_cuts(OP_OFF);
    if (part < 0 || part == 3) test_cuts(OP_CHANGE);
    printf(s_failed ? "%d vault checks FAILED\n" : "vault: all checks passed\n", s_failed);
    return s_failed != 0;
}
