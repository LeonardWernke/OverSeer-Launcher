#pragma once
/* Packets for the files over USB: A5 5A, type, number, length (2 bytes), content, CRC-32 of all behind A5 5A. Numbers
 * have the low byte first. What else is on the line, such as log lines, is skipped. Without hardware, tested on the PC
 * (tests/test_usb_frame.c). The other end is site/files.js. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RLP_USBF_DATA 2048U
#define RLP_USBF_HEAD 6U
#define RLP_USBF_MAX  (RLP_USBF_HEAD + RLP_USBF_DATA + 4U)

typedef struct {
    uint8_t *buf; /* RLP_USBF_MAX bytes */
    uint16_t n, len;
} rlp_usbf_rx_t;

typedef enum { RLP_USBF_MORE = 0, RLP_USBF_GOOD, RLP_USBF_BAD } rlp_usbf_got_t;

uint32_t       rlp_usbf_crc(uint32_t crc, const uint8_t *d, size_t len); /* Starts with 0 */
/* GOOD: type in buf[2], number in buf[3], content from buf[RLP_USBF_HEAD], len bytes. */
rlp_usbf_got_t rlp_usbf_feed(rlp_usbf_rx_t *r, uint8_t c);
/* The content is in place already. Returns the length of the whole packet. */
size_t         rlp_usbf_pack(uint8_t *buf, uint8_t type, uint8_t number, size_t len);
/* For the start of a session: true once the line "files" came. */
bool           rlp_usbf_hail(uint8_t *at, uint8_t c);

static inline uint32_t rlp_usbf_u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static inline void rlp_usbf_put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i));
}
