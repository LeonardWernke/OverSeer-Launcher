#pragma once
/*
 * Display fixes for apps from other people, applied while the app is written to flash.
 *
 * The rules look for the code or table with which a graphics library sets up the ILI9341, not for
 * a certain app, so they work for every version of every app that uses the library:
 *
 *   Size    An app that turns the picture in the chip (swap X/Y) and still gives the upright size
 *           240x320 shows a cropped picture on its side. The two numbers are exchanged.
 *   Turn    Only on request. Register 0xB6 holds the direction of the rows and columns of the
 *           panel. Changing both turns the picture by 180 degrees, whatever the app does.
 *
 *   Radio   Only on request. ESP-IDF starts Wi-Fi and Bluetooth only if a mark in the app's settings
 *           has the value that the driver expects. Each copy of the mark gets another value, so
 *           the start fails with an ordinary error. This keeps honest apps off the air. It is no
 *           wall against an app that was written to get around it.
 *
 *   Monitor Only on request. A small program (monitor/) is added as one more part of the app, and two
 *           jumps in the app's interrupt table lead to it. It shows the app's screen over USB and can end
 *           the app. scripts/add_monitor.py does the same on a PC.
 *
 *   Room    Only on request, with the monitor. Unused space behind the code of the app, for the module that
 *           sends the picture over the app's Wi-Fi. app_net.c fills it when the whole app is there.
 *
 * An app image holds a checksum and a SHA-256 of itself. Both are checked against the original
 * and then written new, so a damaged download is still found.
 *
 * No ESP-IDF includes: tested on the PC (tests/test_app_fix_logic.c).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef ESP_PLATFORM
#include "mbedtls/sha256.h"
typedef mbedtls_sha256_context rlp_fix_sha_t;
#else
#include "sha256.h" /* loader/ */
typedef sha256_t rlp_fix_sha_t;
#endif

#define RLP_FIX_KEEP 32U   /* Bytes held back, so that a rule also matches between two blocks */
#define RLP_FIX_BUF  2048U
#define RLP_RADIO_WIFI 1U
#define RLP_RADIO_BT   2U
#define RLP_FIX_VECTORS 0x3C0U /* Bytes of the interrupt table that the monitor needs to know */

typedef enum {
    RLP_MON_NONE = 0,   /* Not asked for */
    RLP_MON_ADDED,
    RLP_MON_ODD_TABLE,  /* The interrupt table is built in another way. The app is written without it */
    RLP_MON_CONFLICT,   /* Found too late: the app uses the same memory. This image must not be used */
} rlp_mon_t;

typedef bool (*rlp_fix_write_t)(void *user, uint32_t off, const uint8_t *data, size_t len);

typedef struct {
    rlp_fix_write_t write;
    void           *user;
    bool            turn;
    bool            no_turn;    /* Never turn. Set after rlp_fix_init() */
    uint8_t         block;      /* RLP_RADIO_WIFI, RLP_RADIO_BT: set after rlp_fix_init() */
    const uint8_t  *monitor;    /* k_monitor_image, NULL: no monitor. Set after rlp_fix_init() */
    uint32_t        monitor_len;
    uint32_t        touch[2];   /* From rlp_cal_touch(), 0: the monitor takes no touches */
    uint32_t        room;       /* Bytes behind the code, a multiple of 16. 0: none. Only with the monitor */
    uint32_t        room_at;    /* Result: where they start in the written app. 0: the app has no code in flash */
    uint32_t        room_addr;  /* Result: their address when the app runs, a multiple of 16 */
    rlp_mon_t       mon;        /* Result */
    uint8_t         wifi;       /* Result: number of marks. 0: the app has no Wi-Fi */
    uint8_t         bt;
    uint8_t         sized;      /* Result: number of places changed */
    uint8_t         turned;
    bool            damaged;    /* The hash of the original does not match */

    uint8_t         buf[RLP_FIX_BUF + RLP_FIX_KEEP];
    uint32_t        fill;
    uint32_t        out_off;    /* Offset of buf[0] in the app */
    uint32_t        scanned;    /* Bytes at the start of buf that no rule may change any more */
    uint32_t        in_off;
    uint32_t        next_hdr;   /* Offset of the next segment header */
    uint32_t        end;        /* First byte after the segments, 0: not known yet */
    uint8_t         segs_left;
    uint8_t         hdr[8];
    bool            has_hash;
    uint8_t         delta;      /* Change of the checksum */
    uint8_t         orig[32];
    uint32_t        vec_at;     /* Offset of the interrupt table in the app, 0: not seen */
    uint32_t        own_user;   /* Address of the app's own handler */
    bool            vec_done;
    bool            end_of_hdr; /* The header of a part is complete */
    uint32_t        room_in;    /* Offset of the end of the code in the app, 0: not seen */
    uint32_t        added;      /* Bytes put in so far */
    bool            conflict;   /* The app uses the memory of the monitor */
    bool            more;       /* One more part is added */
    rlp_fix_sha_t   sha_in;
    rlp_fix_sha_t   sha_out;
} rlp_fix_t;

void rlp_fix_init(rlp_fix_t *f, bool turn, rlp_fix_write_t write, void *user);
/* The app in order, from its first byte to the last byte of its hash. False: write failed. */
bool rlp_fix_feed(rlp_fix_t *f, const uint8_t *data, size_t len);
/* All bytes of the app were fed. */
bool rlp_fix_complete(const rlp_fix_t *f);
/* Writes the rest. Then look at f->damaged. */
bool rlp_fix_finish(rlp_fix_t *f);
/* Bytes that the monitor adds to an app at most */
uint32_t rlp_fix_monitor_room(uint32_t monitor_len);
/* False: a radio is to be blocked, but the app has only one copy of the mark, which cannot differ
 * from itself. */
bool rlp_fix_blocked(const rlp_fix_t *f);
void rlp_fix_free(rlp_fix_t *f);
