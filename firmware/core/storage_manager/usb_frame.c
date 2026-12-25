#include "storage_manager/usb_frame.h"

uint32_t rlp_usbf_crc(uint32_t crc, const uint8_t *d, size_t len) {
    static const uint32_t k_t[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C,
    };
    crc = ~crc;
    while (len-- > 0U) {
        crc ^= *d++;
        crc = k_t[crc & 15U] ^ crc >> 4;
        crc = k_t[crc & 15U] ^ crc >> 4;
    }
    return ~crc;
}

rlp_usbf_got_t rlp_usbf_feed(rlp_usbf_rx_t *r, uint8_t c) {
    if (r->n == 0U) {
        if (c == 0xA5U) r->buf[r->n++] = c;
        return RLP_USBF_MORE;
    }
    if (r->n == 1U && c != 0x5AU) {
        r->n = c == 0xA5U ? 1U : 0U;
        return RLP_USBF_MORE;
    }
    r->buf[r->n++] = c;
    if (r->n == RLP_USBF_HEAD) {
        r->len = (uint16_t)(r->buf[4] | r->buf[5] << 8);
        if (r->len > RLP_USBF_DATA) {
            r->n = 0;
            return RLP_USBF_BAD;
        }
    }
    if (r->n < RLP_USBF_HEAD || r->n < RLP_USBF_HEAD + r->len + 4U) return RLP_USBF_MORE;
    r->n = 0;
    const size_t end = RLP_USBF_HEAD + r->len;
    return rlp_usbf_crc(0, r->buf + 2, end - 2U) == rlp_usbf_u32(r->buf + end) ? RLP_USBF_GOOD : RLP_USBF_BAD;
}

size_t rlp_usbf_pack(uint8_t *buf, uint8_t type, uint8_t number, size_t len) {
    buf[0] = 0xA5U;
    buf[1] = 0x5AU;
    buf[2] = type;
    buf[3] = number;
    buf[4] = (uint8_t)len;
    buf[5] = (uint8_t)(len >> 8);
    rlp_usbf_put32(buf + RLP_USBF_HEAD + len, rlp_usbf_crc(0, buf + 2, RLP_USBF_HEAD - 2U + len));
    return RLP_USBF_HEAD + len + 4U;
}

bool rlp_usbf_hail(uint8_t *at, uint8_t c) {
    static const char k_word[] = "files";
    if (c == '\r' || c == '\n') {
        const bool hit = *at == sizeof(k_word) - 1U;
        *at = 0;
        return hit;
    }
    *at = *at < sizeof(k_word) - 1U && c == (uint8_t)k_word[*at] ? (uint8_t)(*at + 1U) : 0xFFU;
    return false;
}
