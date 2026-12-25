/* Encrypted files on the card, with the real mbedTLS. tests/test_open_files.py uses the same example. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mbedtls/sha256.h"
#include "vault/card_file.h"

static int s_failed;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); s_failed++; } } while (0)

static uint8_t s_key[16], s_salt[16];
static char    s_path[400];
static uint8_t s_raw[3 * 4112 + 24 + 8];

static uint8_t sign_at(uint32_t i) { return (uint8_t)(i * 31U + i / 256U); }

static esp_err_t put(uint32_t size, const uint8_t *key) {
    rlp_cfile_t *f;
    uint8_t buf[RLP_CF_BLOCK];
    esp_err_t err = rlp_cf_create(s_path, key, s_salt, &f);
    uint32_t done = 0;
    do {
        const uint32_t n = size - done < sizeof(buf) ? size - done : sizeof(buf);
        for (uint32_t i = 0; i < n; ++i) buf[i] = sign_at(done + i);
        done += n;
        if (err == ESP_OK) err = rlp_cf_write(f, buf, n, done == size);
    } while (err == ESP_OK && done < size);
    const esp_err_t c = rlp_cf_close(f);
    return err != ESP_OK ? err : c;
}

/* Reads all and checks each sign. */
static esp_err_t get(uint32_t size, const uint8_t *key) {
    rlp_cfile_t *f;
    uint8_t buf[RLP_CF_BLOCK];
    uint32_t told = 0, at = 0;
    size_t n;
    esp_err_t err = rlp_cf_open(s_path, key, &f, &told);
    if (err != ESP_OK) return err;
    while ((err = rlp_cf_read(f, buf, &n)) == ESP_OK && n > 0U) {
        for (size_t i = 0; i < n; ++i) if (buf[i] != sign_at(at++)) err = ESP_FAIL;
        if (err != ESP_OK) break;
    }
    rlp_cf_close(f);
    if (err == ESP_OK) CHECK(told == size && at == size);
    return err;
}

static size_t load(void) {
    FILE *f = fopen(s_path, "rb");
    const size_t n = fread(s_raw, 1, sizeof(s_raw), f);
    fclose(f);
    return n;
}
static void save(size_t n) {
    FILE *f = fopen(s_path, "wb");
    fwrite(s_raw, 1, n, f);
    fclose(f);
}

static void test_id_and_room(void) {
    char id[RLP_CF_ID_TEXT], other[RLP_CF_ID_TEXT];
    uint8_t k2[16];
    memcpy(k2, s_key, sizeof(k2));
    k2[15] ^= 1U;
    CHECK(rlp_cf_id_text(s_key, id) && strlen(id) == 8U && rlp_cf_id_text(k2, other) && strcmp(id, other) != 0);
    CHECK(put(10, s_key) == ESP_OK && load() > 8U);
    char head[RLP_CF_ID_TEXT];
    snprintf(head, sizeof(head), "%02x%02x%02x%02x", s_raw[4], s_raw[5], s_raw[6], s_raw[7]);
    CHECK(strcmp(id, head) == 0); /* The name of a copy says which key opens it */

    rlp_cfile_t *f;
    uint8_t b[RLP_CF_BLOCK];
    CHECK(rlp_cf_create(s_path, NULL, NULL, &f) == ESP_OK && rlp_cf_reserve(f, 5000) == ESP_OK);
    for (uint32_t i = 0; i < 4096U; ++i) b[i] = sign_at(i);
    CHECK(rlp_cf_write(f, b, 4096, false) == ESP_OK);
    for (uint32_t i = 0; i < 904U; ++i) b[i] = sign_at(4096U + i);
    CHECK(rlp_cf_write(f, b, 904, true) == ESP_OK && rlp_cf_close(f) == ESP_OK);
    CHECK(get(5000, NULL) == ESP_OK);
    CHECK(rlp_cf_create(s_path, s_key, s_salt, &f) == ESP_OK && rlp_cf_reserve(f, 10) != ESP_OK);
    rlp_cf_close(f);
}

int main(int argc, char **argv) {
    snprintf(s_path, sizeof(s_path), "%s/card_test.enc", argc > 1 ? argv[1] : ".");
    for (int i = 0; i < 16; ++i) { s_key[i] = (uint8_t)i; s_salt[i] = (uint8_t)(0xF0 + i); }

    /* Every size around the edges, encrypted and not */
    static const uint32_t sizes[] = { 0, 1, 15, 16, 17, 4080, 4095, 4096, 4097, 8191, 8192, 8193, 12288 };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        CHECK(put(sizes[i], s_key) == ESP_OK && get(sizes[i], s_key) == ESP_OK);
        CHECK(load() == rlp_cf_sealed_size(sizes[i]));
        CHECK(put(sizes[i], NULL) == ESP_OK && load() == sizes[i] && get(sizes[i], NULL) == ESP_OK);
    }

    test_id_and_room();

    /* The same bytes as the tool on the PC */
    CHECK(put(5000, s_key) == ESP_OK);
    uint8_t sha[32];
    char hex[65];
    const size_t len = load();
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    mbedtls_sha256_update(&c, s_raw, len);
    mbedtls_sha256_finish(&c, sha);
    for (int i = 0; i < 32; ++i) sprintf(hex + 2 * i, "%02x", sha[i]);
    if (strcmp(hex, "fb9fdd332c67abf116abdad0e78e0dd4e61e0933d6843754211ad1472d3e3618") != 0) { printf("FAIL example: %s\n", hex); s_failed++; }
    for (size_t i = 0; i + 8U < len; ++i) { /* Nothing readable is left */
        uint8_t w[8];
        for (uint32_t k = 0; k < 8U; ++k) w[k] = sign_at(100U + k);
        CHECK(memcmp(s_raw + i, w, 8) != 0);
    }

    /* No byte may change: head, both blocks, both tags */
    for (size_t i = 0; i < len; i += i < 60U || i > len - 20U ? 1U : 97U) {
        s_raw[i] ^= 4U;
        save(len);
        CHECK(get(5000, s_key) != ESP_OK);
        s_raw[i] ^= 4U;
    }
    /* Cut off anywhere, also exactly after a block */
    for (size_t n = 0; n < len; n += n < 60U ? 1U : 41U) { save(n); CHECK(get(5000, s_key) != ESP_OK); }
    save(24 + 4112);
    CHECK(get(4096, s_key) == ESP_ERR_INVALID_CRC);
    save(len);
    CHECK(get(5000, s_key) == ESP_OK);
    /* Two blocks change places */
    CHECK(put(12288, s_key) == ESP_OK && load() == 24U + 3U * 4112U);
    static uint8_t t[4112];
    memcpy(t, s_raw + 24, 4112);
    memcpy(s_raw + 24, s_raw + 24 + 4112, 4112);
    memcpy(s_raw + 24 + 4112, t, 4112);
    save(24U + 3U * 4112U);
    CHECK(get(12288, s_key) == ESP_ERR_INVALID_CRC);

    /* Another key, another file, no file */
    CHECK(put(100, s_key) == ESP_OK);
    uint8_t other[16];
    memcpy(other, s_key, 16);
    other[15] ^= 1U;
    CHECK(get(100, other) == ESP_ERR_INVALID_STATE);
    CHECK(put(100, NULL) == ESP_OK && get(100, s_key) == ESP_ERR_NOT_SUPPORTED);
    remove(s_path);
    CHECK(get(100, s_key) == ESP_ERR_NOT_FOUND);

    /* The code: there and back, forgiving in how it is typed, strict in what it is */
    char code[RLP_CF_CODE_LEN];
    uint8_t k[16];
    rlp_cf_code(s_key, code);
    if (strcmp(code, "000G-40R4-0M30-E209-185G-R38E-1Z10") != 0) { printf("FAIL code: %s\n", code); s_failed++; }
    CHECK(strlen(code) == RLP_CF_CODE_LEN - 1U && rlp_cf_code_read(code, k) && !memcmp(k, s_key, 16));
    char typed[64];
    size_t w = 0;
    for (const char *p = code; *p; ++p) typed[w++] = *p == '-' ? ' ' : *p == '0' ? 'o' : *p == '1' ? 'l' : (char)(*p >= 'A' ? *p + 32 : *p);
    typed[w] = '\0';
    memset(k, 0, 16);
    CHECK(rlp_cf_code_read(typed, k) && !memcmp(k, s_key, 16));
    CHECK(!rlp_cf_code_read("", k) && !rlp_cf_code_read("0000", k) && !rlp_cf_code_read("U", k));
    unsigned missed = 0;
    for (size_t i = 0; code[i]; ++i) {
        const char was = code[i];
        if (was == '-') continue;
        code[i] = was == '7' ? '8' : '7';
        missed += rlp_cf_code_read(code, k);
        code[i] = was;
    }
    CHECK(missed == 0U);
    srand(5);
    for (int r = 0; r < 2000; ++r) {
        for (int i = 0; i < 16; ++i) other[i] = (uint8_t)(rand() >> 4);
        rlp_cf_code(other, code);
        CHECK(rlp_cf_code_read(code, k) && !memcmp(k, other, 16));
    }

    CHECK(rlp_cf_is_name("a.enc") && rlp_cf_is_name("A.BIN.ENC") && !rlp_cf_is_name(".enc") && !rlp_cf_is_name("a.en"));
    printf(s_failed ? "%d card file tests failed\n" : "card file tests ok\n", s_failed);
    return s_failed ? 1 : 0;
}
