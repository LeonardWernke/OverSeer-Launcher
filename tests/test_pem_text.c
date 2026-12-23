#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "update_manager/pem_text.h"

#define CANON "-----BEGIN PUBLIC KEY-----\nQUJD\n-----END PUBLIC KEY-----\n"

static void expect_canonical(const char *in) {
    uint8_t out[RLP_PEM_MAX];
    size_t n = 0;
    assert(rlp_pem_normalize(in, strlen(in), out, sizeof(out), &n));
    assert(n == strlen(CANON));
    assert(memcmp(out, CANON, n + 1) == 0);
}

int main(void) {
    expect_canonical(CANON);
    expect_canonical("-----BEGIN PUBLIC KEY-----\nQUJD\n-----END PUBLIC KEY-----");
    expect_canonical("-----BEGIN PUBLIC KEY-----\r\nQUJD\r\n-----END PUBLIC KEY-----\r\n");
    expect_canonical("\n  -----BEGIN PUBLIC KEY-----\nQUJD\n-----END PUBLIC KEY----- \n\n");

    /* Exact capacity: "ab" needs 'a','b','\n',NUL. The guard byte must survive. */
    uint8_t small[5] = {0, 0, 0, 0, 0xA5};
    size_t n = 0;
    assert(rlp_pem_normalize("ab", 2, small, 4, &n) && n == 3 && small[4] == 0xA5);
    assert(!rlp_pem_normalize("abc", 3, small, 4, &n) && small[4] == 0xA5);

    assert(!rlp_pem_normalize(" \r\n", 3, small, 4, &n));
    assert(!rlp_pem_normalize("", 0, small, 4, &n));
    assert(!rlp_pem_normalize(NULL, 3, small, 4, &n));
    printf("ALL PEM TEXT TESTS PASSED!\n");
    return 0;
}
