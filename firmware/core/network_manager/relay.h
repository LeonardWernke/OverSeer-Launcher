#pragma once
/*
 * The web page from anywhere, without a tunnel and without an open port: the board calls a relay by itself, and
 * the browser calls the same relay. The relay (folder relay/) only passes messages on. Board and browser encrypt
 * them with a key that the relay never sees. The browser's requests go to the web server inside the board, which
 * asks for the PIN as always.
 */
#include <stdbool.h>
#include "esp_err.h"
#include "network_manager/relay_logic.h"

typedef enum {
    RLP_RELAY_NONE = 0, /* No settings */
    RLP_RELAY_OFF,
    RLP_RELAY_WAIT,     /* For Wi-Fi, the web page or the clock, or until the next try */
    RLP_RELAY_CALLING,
    RLP_RELAY_UP,
    RLP_RELAY_USED,     /* A browser with the right key is there */
} rlp_relay_state_t;

rlp_relay_state_t rlp_relay_state(void);
const char       *rlp_relay_state_text(rlp_relay_state_t s);
bool              rlp_relay_is_on(void);

/* Saves the address, makes a new key and turns it on. NULL: good. Else what is wrong. */
const char *rlp_relay_set(const char *address);
esp_err_t   rlp_relay_enable(bool on);
esp_err_t   rlp_relay_forget(void);
/* false: no settings. host: may be NULL */
bool        rlp_relay_link(char out[RLP_RELAY_LINK_MAX], char host[RLP_RELAY_HOST_MAX]);

/* Every 500 ms from the UI task */
void rlp_relay_tick(void);
