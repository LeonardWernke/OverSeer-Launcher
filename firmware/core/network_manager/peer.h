#pragma once
/*
 * This board uses another OverSeer board: it sends files to its card, and shows and controls its screen.
 * It signs in at the web page of the other board, like a browser, with the PIN of that board.
 *
 * The PIN only leaves after somebody has compared the certificate, or when it is the one from last time.
 */
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "network_manager/peer_logic.h"

typedef enum {
    RLP_PEER_IDLE = 0,
    RLP_PEER_LOOKING,  /* Asks for the certificate */
    RLP_PEER_ASK_PIN,  /* fp: to compare. known: it is the board from last time */
    RLP_PEER_SIGN_IN,
    RLP_PEER_READY,
    RLP_PEER_SENDING,
    RLP_PEER_SCREEN,
    RLP_PEER_FAILED,   /* msg says why */
} rlp_peer_state_t;

typedef struct {
    rlp_peer_state_t state;
    bool     known;
    char     host[RLP_PEER_HOST_MAX];
    char     fp[24];
    char     msg[64];     /* Also the result of the last file, with RLP_PEER_READY */
    uint32_t done, total; /* Bytes of the file */
    uint8_t  live;        /* rlp_live_state_t of the other board */
    bool     view_only;
} rlp_peer_status_t;

void      rlp_peer_get(rlp_peer_status_t *out);
bool      rlp_peer_busy(void); /* Works right now */
void      rlp_peer_last_host(char out[RLP_PEER_HOST_MAX]);

esp_err_t rlp_peer_look(const char *host);
esp_err_t rlp_peer_sign_in(const char *pin);
esp_err_t rlp_peer_send(const char *path); /* A file on the card */
esp_err_t rlp_peer_screen(bool on);
void      rlp_peer_cancel(void);           /* The file */
void      rlp_peer_leave(void);

#if !RLP_HEADLESS
/* UI task: the next part of the picture. NULL: none. Give it back when it is drawn. */
typedef struct { uint16_t w, h, y, lines; const uint8_t *px; } rlp_peer_band_t;
bool rlp_peer_band_take(rlp_peer_band_t *out);
void rlp_peer_band_give(void);
/* In pixels of the other board */
void rlp_peer_touch(bool down, uint16_t x, uint16_t y);
#endif
