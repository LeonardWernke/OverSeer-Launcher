/* The scrub on a flash in RAM that behaves like the real one: writing only clears bits. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vault/vault_scrub_logic.h"

static int s_failed;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); s_failed++; } } while (0)
#define SECTORS 8U
static uint8_t s_flash[SECTORS * 4096U], s_buf[4096U + 64U];
static int s_steps = -1; /* Changes until the power fails */

static bool rd(void *a, uint32_t at, void *o, size_t n) { (void)a; memcpy(o, s_flash + at, n); return true; }
static bool power(void) { if (s_steps == 0) return false; if (s_steps > 0) s_steps--; return true; }
static bool wr(void *a, uint32_t at, const void *d, size_t n) {
    (void)a;
    if (!power()) return false;
    for (size_t i = 0; i < n; ++i) s_flash[at + i] &= ((const uint8_t *)d)[i];
    return true;
}
static bool er(void *a, uint32_t at) {
    (void)a;
    CHECK(at % 4096U == 0U);
    if (!power()) return false;
    memset(s_flash + at, 0xFF, 4096);
    return true;
}
static const rlp_scrub_io_t k_io = { rd, wr, er, NULL };
static bool has(const char *t) {
    for (size_t i = 0; i + strlen(t) <= sizeof(s_flash); ++i) if (!memcmp(s_flash + i, t, strlen(t))) return true;
    return false;
}

static uint32_t crc(const uint8_t *p, size_t n) { /* Written in another way than the one that is tested */
    static uint32_t t[256];
    for (uint32_t i = 0; i < 256; ++i) { uint32_t c = i; for (int k = 0; k < 8; ++k) c = c & 1U ? 0xEDB88320U ^ (c >> 1) : c >> 1; t[i] = c; }
    uint32_t c = 0;
    while (n--) c = t[(c ^ *p++) & 0xFFU] ^ (c >> 8);
    return ~c;
}
static void page(uint32_t sector, uint32_t state) {
    uint8_t *p = s_flash + sector * 4096U;
    memset(p, 0xFF, 4096);
    memcpy(p, &state, 4);
    memcpy(p + 4, &sector, 4);
    p[8] = 0xFE;
    const uint32_t c = crc(p + 4, 24);
    memcpy(p + 28, &c, 4);
}
static void entry(uint32_t sector, unsigned i, unsigned st, const char *text) {
    uint8_t *p = s_flash + sector * 4096U;
    p[32 + i / 4] &= (uint8_t)~((3U ^ st) << (i % 4U * 2U));
    if (text) memcpy(p + 64 + i * 32U, text, strlen(text));
}

static void test_nvs(void) {
    memset(s_flash, 0xFF, sizeof(s_flash));
    page(0, 0xFFFFFFFCU);
    entry(0, 0, 2, "live-one");
    entry(0, 1, 0, "dead-one");
    entry(0, 125, 0, "dead-last");
    page(1, 0xFFFFFFFEU);
    entry(1, 5, 0, "dead-two");
    entry(1, 6, 2, "live-two");
    page(2, 0xFFFFFFFCU);
    entry(2, 0, 2, "broken-page");
    s_flash[2U * 4096U + 5U] ^= 1U; /* Its header is wrong: NVS does not read it any more */
    memcpy(s_flash + 3U * 4096U + 500U, "half-erased", 11);
    uint8_t *save = malloc(sizeof(s_flash));
    memcpy(save, s_flash, sizeof(s_flash));
    int cuts = 0;
    for (;; ++cuts) { /* Power cut after each change, then once more */
        memcpy(s_flash, save, sizeof(s_flash));
        uint32_t n = 0;
        s_steps = cuts;
        const bool whole = rlp_scrub_nvs(&k_io, 4U * 4096U, s_buf, &n);
        s_steps = -1;
        CHECK(rlp_scrub_nvs(&k_io, 4U * 4096U, s_buf, &n));
        CHECK(!has("dead-") && !has("broken-page") && !has("half-erased") && has("live-one") && has("live-two"));
        /* Header and states stay as they were */
        CHECK(!memcmp(s_flash, save, 64) && !memcmp(s_flash + 4096, save + 4096, 64));
        n = 0;
        CHECK(rlp_scrub_nvs(&k_io, 4U * 4096U, s_buf, &n) && n == 0U);
        if (whole) break;
    }
    CHECK(cuts == 5);
    free(save);
}

static void test_spiffs(void) {
    memset(s_flash, 0xFF, sizeof(s_flash));
    const uint8_t dead[2] = {0, 0}, live[2] = {3, 0x80};
    memcpy(s_flash + 0, live, 2);
    memcpy(s_flash + 2, dead, 2);
    memcpy(s_flash + 256, "live-file", 9);
    memcpy(s_flash + 512, "old-password", 12);
    memcpy(s_flash + 4096 + 28, dead, 2);
    memcpy(s_flash + 4096 + 15 * 256, "last-page", 9);
    uint32_t n = 0;
    CHECK(rlp_scrub_spiffs(&k_io, 2U * 4096U, s_buf, &n) && n == 2U);
    CHECK(has("live-file") && !has("old-password") && !has("last-page") && s_flash[0] == 3U);
    n = 0;
    CHECK(rlp_scrub_spiffs(&k_io, 2U * 4096U, s_buf, &n) && n == 0U);
}

static void test_copies(void) {
    static const rlp_scrub_needle_t k[] = {
        { (const uint8_t *)"secret-wifi-pass", 16, 0 }, { (const uint8_t *)"4PLR\x04\x00", 6, 700 },
    };
    const rlp_scrub_area_t used[] = { { 0, 2U * 4096U + 10U }, { 6U * 4096U, 7U * 4096U } };
    memset(s_flash, 0x55, sizeof(s_flash));
    memcpy(s_flash + 100, k[0].data, 16);               /* In the app */
    memcpy(s_flash + 2U * 4096U + 2000U, k[0].data, 16); /* Last sector of the app: stays */
    memcpy(s_flash + 4U * 4096U - 8U, k[0].data, 16);    /* Over an edge in free space */
    memcpy(s_flash + 6U * 4096U - 100U, k[1].data, 6);   /* Its tail reaches into data of the app */
    uint32_t gone = 0, left = 0;
    CHECK(rlp_scrub_copies(&k_io, sizeof(s_flash), k, 2, used, 2, s_buf, &gone, &left));
    CHECK(left == 2U && gone == 3U);
    CHECK(!memcmp(s_flash + 100, k[0].data, 16) && s_flash[3U * 4096U] == 0xFF && s_flash[4U * 4096U] == 0xFF);
    CHECK(s_flash[5U * 4096U] == 0xFF && s_flash[6U * 4096U] == 0x55 && s_flash[7U * 4096U] == 0x55);
}

int main(void) {
    test_nvs();
    test_spiffs();
    test_copies();
    printf(s_failed ? "%d scrub checks FAILED\n" : "vault scrub: all checks passed\n", s_failed);
    return s_failed != 0;
}
