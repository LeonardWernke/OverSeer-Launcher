#pragma once
/*
 * Picture of a finished app over its own Wi-Fi: finds in the app what the module (app_net/) needs.
 *
 * Most apps are made with the ready-made libraries of Arduino-ESP32. The functions for network and tasks
 * are then the same in each app, only at other addresses. They are found by a hash of their instructions
 * without what the linker changes (net_sigs.h). The search never guesses:
 *   - The app names the version of its libraries, and only known versions count.
 *   - Each function must be there exactly once.
 *   - Calls between the functions must lead to the same places (net_rule_t). Every function has such a proof.
 *   - The address of the app's network thread stands in exactly one place. That place starts the module.
 * If one of this fails, the app stays without the module.
 *
 * No ESP-IDF includes: tested on the PC (tests/test_app_net.c).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { /* The order of scripts/make_app_net_sigs.py and of the module's table */
    NET_FN_THREAD = 0, NET_FN_TASK, NET_FN_DELAY, NET_FN_SOCKET, NET_FN_BIND, NET_FN_LISTEN, NET_FN_ACCEPT,
    NET_FN_RECV, NET_FN_SEND, NET_FN_CLOSE, NET_FN_FCNTL,
    NET_FN_NEEDED,
    NET_FN_ALL = NET_FN_NEEDED + 2,
} net_fn_t;

typedef struct { uint64_t hash; uint16_t count; uint16_t frame; } net_sig_t; /* Instructions, stack of the function */
/* Call number `call` of function `fn` leads to function `to`, or, from NET_FN_ALL on, to the same place as
 * every other call with this number. */
typedef struct { uint8_t fn, call, to; } net_rule_t;
typedef struct { const char *version; const net_sig_t *sigs; const net_rule_t *rules; uint8_t rule_count; } net_lib_t;

#define NET_KEY_LEN 22U

typedef enum {
    NET_OK = 0,
    NET_BAD_IMAGE,
    NET_NO_VERSION,   /* Built with libraries that are not known */
    NET_NO_FUNCTION,  /* Not there, or more than one place looks like it */
    NET_NO_PROOF,     /* The calls do not fit together */
    NET_NO_POINTER,
} net_err_t;

typedef struct {
    uint32_t fn[NET_FN_ALL]; /* Addresses */
    uint32_t pointer_at;     /* Offset in the image: here stands the address of the network thread */
    uint8_t  missing;        /* NET_NO_FUNCTION: which one */
} net_found_t;

/* img: the whole app image, byte by byte readable */
net_err_t rlp_net_find(const uint8_t *img, uint32_t len, net_found_t *out);
/* Size of the module, a multiple of 16 */
uint32_t rlp_net_size(void);
/* buf: the module as it was built (parts.h). Makes it the one for this app, for the address `at`. `box`: address of mon_net in the monitor. */
void rlp_net_build(uint32_t *buf, const net_found_t *f, uint32_t at, uint32_t box, const char key[NET_KEY_LEN]);
/* What the changed pointer must be: address of the entry of this module, after rlp_net_build() */
uint32_t rlp_net_entry(const uint32_t *mod);
/* start: the first bytes of a module, at least RLP_NET_START of them. False: this is none. */
#define RLP_NET_START 104U
bool rlp_net_key_of(const uint8_t *start, char key[NET_KEY_LEN + 1U]);
