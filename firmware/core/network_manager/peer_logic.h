#pragma once
/* Parts of peer.c that are tested on the PC (tests/test_peer_logic.c). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RLP_PEER_HOST_MAX 64U
#define RLP_PEER_W_MAX    480U
#define RLP_PEER_LINES    8U

/* "192.168.1.20", "https://192.168.1.20/" or a name. Only the host is kept. */
bool rlp_peerl_host(const char *in, char out[RLP_PEER_HOST_MAX]);
/* "/api/fs/put?new=1&path=/sdcard/NAME", with NAME encoded for an address. */
bool rlp_peerl_put_path(const char *name, char *out, size_t cap);
/* The value of "key":"value" when it is made of hex digits only. */
bool rlp_peerl_hex(const char *json, const char *key, char *out, size_t cap);

/* Reads the answer of /api/screen, in pieces of any size: 8 bytes, then the bands of live_view.h. */
typedef struct {
    uint8_t   head[8]; /* state, mode, width, height, see h_screen() */
    uint32_t  got;     /* Bytes of the head or of the band head */
    uint8_t   band[4];
    uint32_t  left;    /* Packed bytes of this band */
    uint32_t  px, want;
    uint8_t   run;     /* Pixels that follow */
    uint8_t   half;    /* Bytes of a pixel, 0 to 2 */
    uint8_t   val[2];
    bool      same, in_band, bad;
    uint8_t  *out;     /* RLP_PEER_LINES * width * 2 bytes */
    uint32_t  cap;
} rlp_peer_dec_t;

void rlp_peerl_begin(rlp_peer_dec_t *d, uint8_t *out, uint32_t cap);
/* Returns how many bytes it took. *full: a band is complete in out, so use it and go on with the rest. */
size_t rlp_peerl_feed(rlp_peer_dec_t *d, const uint8_t *in, size_t n, bool *full);
static inline uint16_t rlp_peerl_w(const rlp_peer_dec_t *d) { return (uint16_t)(d->head[2] | d->head[3] << 8); }
static inline uint16_t rlp_peerl_h(const rlp_peer_dec_t *d) { return (uint16_t)(d->head[4] | d->head[5] << 8); }
/* Line of the band in out, from the top */
static inline uint16_t rlp_peerl_y(const rlp_peer_dec_t *d) { return (uint16_t)(d->band[0] * RLP_PEER_LINES); }

/* Where a picture of w x h goes on a display of dw x dh: as large as possible, in the middle, same shape. */
typedef struct { uint16_t x, y, w, h; } rlp_peer_fit_t;
rlp_peer_fit_t rlp_peerl_fit(uint16_t w, uint16_t h, uint16_t dw, uint16_t dh);
