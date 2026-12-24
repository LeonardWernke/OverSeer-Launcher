/* Suggested passphrases and the mark of launchers that know the vault. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../firmware/core/vault/vault_extra.c"

static int s_failed;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); s_failed++; } } while (0)

void mbedtls_platform_zeroize(void *p, size_t n) { memset(p, 0, n); }
static int s_fixed = -1;
static bool s_broken;
esp_err_t rlp_vault_random(void *out, size_t n) {
    if (s_broken) return ESP_FAIL;
    for (size_t i = 0; i < n; ++i) ((uint8_t *)out)[i] = (uint8_t)(rand() >> 4);
    if (s_fixed >= 0) {
        const uint16_t v = (uint16_t)s_fixed++;
        memcpy(out, &v, n);
    }
    return ESP_OK;
}
bool rlp_vault_pass_ok(const char *p) { return strlen(p) >= 16U; }

int main(void) {
    /* The list: right number of words, all short, plain letters */
    const char *w;
    size_t total = 0;
    for (uint32_t i = 0; i < RLP_WORD_COUNT; ++i) {
        const size_t l = word_at(i, &w);
        CHECK(l >= 3U && l <= 5U);
        total += l + 1U;
    }
    CHECK(total == sizeof(k_words) - 1U);

    char p[6U * RLP_VAULT_SUGGEST_WORDS], small[20];
    static unsigned seen[RLP_WORD_COUNT];
    srand(7);
    for (int i = 0; i < 43200; ++i) {
        CHECK(rlp_vault_suggest(p, sizeof(p)) == ESP_OK);
        if (i >= 2000 && i % 100) continue;
        unsigned spaces = 0;
        for (const char *c = p; *c; ++c) {
            CHECK(*c == ' ' || *c == '-' || (*c >= 'a' && *c <= 'z')); /* yo-yo */
            spaces += *c == ' ';
        }
        CHECK(spaces == RLP_VAULT_SUGGEST_WORDS - 1U);
    }
    CHECK(rlp_vault_suggest(small, sizeof(small)) == ESP_ERR_INVALID_SIZE);
    s_broken = true;
    strcpy(p, "x");
    CHECK(rlp_vault_suggest(p, sizeof(p)) == ESP_FAIL && p[0] == '\0');
    s_broken = false;

    /* Every number from 0 to 65535 in order: each word comes equally often */
    s_fixed = 0;
    while (s_fixed < 64800) {
        CHECK(rlp_vault_suggest(p, sizeof(p)) == ESP_OK);
        for (char *t = strtok(p, " "); t; t = strtok(NULL, " ")) {
            for (uint32_t i = 0; i < RLP_WORD_COUNT; ++i) {
                const size_t l = word_at(i, &w);
                if (strlen(t) == l && !memcmp(w, t, l)) { seen[i]++; break; }
            }
        }
    }
    for (uint32_t i = 0; i < RLP_WORD_COUNT; ++i) CHECK(seen[i] == 50U);
    /* The rest would give the first words more often: skipped */
    s_fixed = 64800;
    char first[8] = "";
    CHECK(rlp_vault_suggest(p, sizeof(p)) == ESP_OK);
    sscanf(p, "%7s", first);
    CHECK(s_fixed > 65535 && !strncmp(k_words, first, strlen(first)));

    /* The mark, cut at every place */
    static const char img[] = "..OverSeer vOverSeer vault OOverSeer vault rec 1..";
    const size_t end = strstr(img, "rec ") + 4 - img;
    for (size_t cut = 0; cut <= sizeof(img); ++cut) {
        size_t at = 0;
        const bool a = rlp_vault_mark_feed(&at, img, cut);
        CHECK(a == (cut >= end));
        CHECK(rlp_vault_mark_feed(&at, img + cut, sizeof(img) - cut));
    }
    size_t at = 0;
    CHECK(!rlp_vault_mark_feed(&at, "OverSeer 2.4.0 OverSeer vault", 29));
    if (!s_failed) printf("vault extra: all checks passed\n");
    return s_failed != 0;
}
