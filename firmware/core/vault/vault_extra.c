#include "vault/vault_extra.h"

#include <stdint.h>
#include <string.h>
#include "mbedtls/platform_util.h"
#include "vault/vault.h"
#include "vault/vault_words.h"

static size_t word_at(uint32_t want, const char **word) {
    const char *p = k_words;
    while (want-- > 0U) p = strchr(p, ' ') + 1;
    *word = p;
    return (size_t)(strchr(p, ' ') - p);
}

esp_err_t rlp_vault_suggest(char *out, size_t cap) {
    /* Numbers from here on are thrown away: otherwise the first words would come more often. */
    const uint16_t kEnd = (uint16_t)(65536U - 65536U % RLP_WORD_COUNT);
    do {
        size_t n = 0;
        for (unsigned i = 0; i < RLP_VAULT_SUGGEST_WORDS; ++i) {
            uint16_t r;
            do {
                const esp_err_t err = rlp_vault_random(&r, sizeof(r));
                if (err != ESP_OK) {
                    mbedtls_platform_zeroize(out, cap);
                    return err;
                }
            } while (r >= kEnd);
            const char *w;
            const size_t l = word_at(r % RLP_WORD_COUNT, &w);
            r = 0;
            if (n + l + 2U > cap) return ESP_ERR_INVALID_SIZE;
            if (n > 0U) out[n++] = ' ';
            memcpy(out + n, w, l);
            n += l;
            out[n] = '\0';
        }
    } while (!rlp_vault_pass_ok(out)); /* Almost never: the same word again and again */
    return ESP_OK;
}

/* Also in the data of each record, see rec_aad() in vault.c. The first letter comes only once in it. */
static const char k_mark[] = "OverSeer vault rec ";

bool rlp_vault_mark_feed(size_t *at, const void *data, size_t len) {
    const size_t want = sizeof(k_mark) - 1U;
    const char *p = data;
    for (size_t i = 0; i < len && *at < want; ++i) {
        if (p[i] == k_mark[*at]) ++*at;
        else *at = p[i] == k_mark[0] ? 1U : 0U;
    }
    return *at == want;
}
