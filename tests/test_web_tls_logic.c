#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "web_ui/web_tls_logic.h"

int main(void) {
    uint8_t digest[RLP_TLS_FP_FULL_BYTES];
    for (size_t i = 0; i < sizeof(digest); ++i) {
        digest[i] = (uint8_t)(0xABU + i);
    }

    char short_fp[RLP_TLS_FP_SHORT_STR_LEN] = {0};
    assert(rlp_tls_format_fp_short(digest, short_fp));
    assert(strcmp(short_fp, "AB:AC:AD:AE:AF:B0:B1:B2") == 0);

    char full_fp[RLP_TLS_FP_FULL_STR_LEN] = {0};
    assert(rlp_tls_format_fp_full(digest, full_fp));
    assert(strlen(full_fp) == 32 * 3 - 1);
    assert(strncmp(full_fp, "AB:AC:AD:AE:AF:B0:B1:B2:", 24) == 0);
    assert(strcmp(full_fp + strlen(full_fp) - 5, "C9:CA") == 0);

    uint8_t sample[8] = { 0xAB, 0xCD, 0xEF, 0x01, 0x23, 0x45, 0x67, 0x89 };
    char buf[RLP_TLS_FP_SHORT_STR_LEN] = {0};
    assert(rlp_tls_format_fp(sample, 8, buf, sizeof(buf)));
    assert(strcmp(buf, "AB:CD:EF:01:23:45:67:89") == 0);

    /* Guard byte check for exact buffer capacity (1 byte needs 3 chars: "AB\0"). */
    char small[4] = { 'X', 'X', 'X', 0x5A };
    assert(rlp_tls_format_fp(sample, 1, small, 3));
    assert(strcmp(small, "AB") == 0 && (unsigned char)small[3] == 0x5A);

    assert(!rlp_tls_format_fp(sample, 1, small, 2));
    assert(small[0] == '\0');
    assert(!rlp_tls_format_fp(sample, 0, buf, sizeof(buf)));
    assert(!rlp_tls_format_fp(NULL, 8, buf, sizeof(buf)));
    assert(!rlp_tls_format_fp(sample, 8, NULL, sizeof(buf)));

    printf("ALL WEB TLS LOGIC TESTS PASSED!\n");
    return 0;
}
