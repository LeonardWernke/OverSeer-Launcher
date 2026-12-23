#pragma once
/* Picture data and input events for the live screen on the web page. No ESP-IDF includes, so this is
 * tested on the PC. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The screen is sent in bands of this many lines, only those that changed. */
#define RLP_LIVE_LINES 8U

/* Most bytes that rlp_live_pack() writes for n pixels. */
#define RLP_LIVE_PACK_MAX(n) ((n) * 2U + (n) / 128U + 1U)

/* Packs pixels of two bytes. A count byte c, then:
 *   c < 128:  one pixel, which repeats c + 1 times
 *   c >= 128: c - 127 different pixels
 * Returns the number of bytes, 0 if they do not fit. */
size_t rlp_live_pack(const uint8_t *px, size_t n, uint8_t *out, size_t cap);

/* One bit per band. */
uint64_t rlp_live_bands(int y1, int y2);
uint64_t rlp_live_all(unsigned height);

/* ---- Input: pointer and keys in the order they came ---- */

typedef enum { RLP_LIVE_EV_NONE = 0, RLP_LIVE_EV_DOWN, RLP_LIVE_EV_UP, RLP_LIVE_EV_KEY } rlp_live_ev_type_t;

typedef struct {
    uint8_t type;
    uint8_t key;  /* 32 to 126, or 8 (backspace), 13 (enter), 27 (escape) */
    int16_t x, y;
} rlp_live_ev_t;

#define RLP_LIVE_QUEUE 48U
typedef struct {
    rlp_live_ev_t ev[RLP_LIVE_QUEUE];
    uint8_t       first, count;
    bool          down;    /* What the user interface was told last */
    int16_t       x, y;
    uint32_t      last_ms; /* Last sign of life while down */
} rlp_live_input_t;

#define RLP_LIVE_HOLD_MS 3000U /* The page repeats a held button every second */

bool rlp_live_key_ok(int key);
/* A full queue drops movements and keys, but never the end of a touch. */
void rlp_live_push(rlp_live_input_t *q, const rlp_live_ev_t *ev);
/* The next state of the pointer. A touch lasts for at least one call, and ends by itself when the page is gone. */
void rlp_live_step(rlp_live_input_t *q, uint32_t now_ms);
/* The next key, 0 if there is none or a touch comes first. */
uint8_t rlp_live_next_key(rlp_live_input_t *q);

#ifdef __cplusplus
}
#endif
