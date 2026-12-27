/* Packets for the files over USB (firmware/core/storage_manager/usb_frame.c). */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "storage_manager/usb_frame.h"

static uint8_t s_in[RLP_USBF_MAX], s_out[RLP_USBF_MAX];

static int feed(rlp_usbf_rx_t *r, const uint8_t *d, size_t n, int *bad) {
    int good = 0;
    for (size_t i = 0; i < n; ++i) {
        const rlp_usbf_got_t g = rlp_usbf_feed(r, d[i]);
        good += g == RLP_USBF_GOOD;
        *bad += g == RLP_USBF_BAD;
    }
    return good;
}

int main(void) {
    assert(rlp_usbf_crc(0, (const uint8_t *)"123456789", 9) == 0xCBF43926U);
    assert(rlp_usbf_crc(rlp_usbf_crc(0, (const uint8_t *)"1234", 4), (const uint8_t *)"56789", 5) == 0xCBF43926U);

    rlp_usbf_rx_t r = { .buf = s_in };
    int bad = 0;
    for (size_t len = 0; len <= RLP_USBF_DATA; len += len < 20 ? 1 : 169) {
        for (size_t i = 0; i < len; ++i) s_out[RLP_USBF_HEAD + i] = (uint8_t)(i * 7U + 0xA5U);
        const size_t n = rlp_usbf_pack(s_out, 'D', 9, len);
        assert(n == len + 10U);
        assert(feed(&r, (const uint8_t *)"I (12) log\xA5\xA5\r\n\xA5", 16, &bad) == 0); /* Log lines before it */
        assert(feed(&r, s_out, n, &bad) == 1 && bad == 0);
        assert(s_in[2] == 'D' && s_in[3] == 9 && r.len == len && memcmp(s_in + RLP_USBF_HEAD, s_out + RLP_USBF_HEAD, len) == 0);
        s_out[n / 2U + 1U] ^= 4U; /* One wrong bit, then the next packet is fine again */
        feed(&r, s_out, n, &bad);
        s_out[n / 2U + 1U] ^= 4U;
        for (int k = 0; r.n != 0U && k < 2100; ++k) feed(&r, (const uint8_t *)" ", 1, &bad);
        assert(feed(&r, s_out, n, &bad) == 1);
        bad = 0;
    }
    /* A length that does not fit is refused at once */
    assert(feed(&r, (const uint8_t *)"\xA5\x5A" "D\0\x01\x08", 6, &bad) == 0 && bad == 1 && r.n == 0);

    uint8_t at = 0;
    int hits = 0;
    for (const char *p = "files\n xfiles\nfilesx\nfile\n\r\nfiles\r\n\nfiles files\n"; *p; ++p) hits += rlp_usbf_hail(&at, (uint8_t)*p);
    assert(hits == 2);
    puts("ALL USB FRAME TESTS PASSED!");
    return 0;
}
