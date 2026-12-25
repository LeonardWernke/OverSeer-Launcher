#pragma once
/*
 * A WireGuard tunnel, so that the web page can be reached from outside without a computer at home.
 * The board connects to one other end that has a fixed place in the internet, such as a router with WireGuard.
 * Only the way to the board and to that network goes through it, never the board's own internet traffic.
 */
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    RLP_VPN_NONE = 0,  /* No settings */
    RLP_VPN_OFF,
    RLP_VPN_WAIT_NET,  /* For Wi-Fi */
    RLP_VPN_WAIT_CRASH, /* 2 minutes after a crash, so that the tunnel can be turned off if it is the reason */
    RLP_VPN_WAIT_TIME, /* For the clock: the other end refuses an old time */
    RLP_VPN_LOOKUP,    /* Of the address of the other end */
    RLP_VPN_CALLING,   /* No answer yet */
    RLP_VPN_UP,
} rlp_vpn_state_t;

typedef struct {
    rlp_vpn_state_t state;
    char     ip[16];   /* Of this board in the tunnel. Empty: no settings */
    char     host[101];
} rlp_vpn_status_t;

void        rlp_vpn_get(rlp_vpn_status_t *out);
const char *rlp_vpn_state_text(rlp_vpn_state_t s);

/* The text of a .conf file. NULL: saved and on. Else what is wrong. */
const char *rlp_vpn_set_conf(const char *text);
esp_err_t   rlp_vpn_enable(bool on);
bool        rlp_vpn_is_on(void); /* Set up and on. It needs the clock */
esp_err_t   rlp_vpn_forget(void);

/* Every 500 ms from the UI task. */
void rlp_vpn_tick(void);
/* Before Wi-Fi goes. From any task. */
void rlp_vpn_down(void);
