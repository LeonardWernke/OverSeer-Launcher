#pragma once
/*
 * Self-destruct: erases everything that belongs to the owner of this board, as in "Wipe device",
 * and also OverSeer's folders on the SD card, or the whole card if chosen. The launcher itself stays, so the board still works.
 *
 * Three ways: the web page (only if allowed at the screen), the screen, and the dead man's switch,
 * which runs when nobody entered the code for the chosen number of days.
 *
 * Everything needs the code. It is stored as a salted hash and is never shown.
 *
 * The same code opens the lock: a locked board shows only the lock screen, after a restart too.
 */
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "system_manager/destruct_logic.h"

#define RLP_DESTRUCT_GRACE_S 900U /* Countdown on the screen before the dead man's switch erases */

typedef struct {
    bool     code_set;
    bool     remote;     /* The web page may start it */
    bool     decoy;      /* Red herring: the screen shows an update while it erases */
    bool     card;       /* Erase the whole SD card, not only OverSeer's folders */
    bool     disable;    /* Afterwards the board does not start any more until it is flashed over USB */
    bool     dead_lock;  /* The dead man's switch locks the board and does not erase it */
    bool     lock_start; /* Lock at every start of OverSeer */
    bool     locked;
    uint8_t  days;       /* Dead man's switch. 0: off */
    uint32_t left_min;   /* Time left, only with days > 0 */
    bool     warn;       /* Remind the user to check in */
    bool     clock_set;  /* False: only the time switched on counts for now */
    bool     grace;      /* Time is over, the countdown runs */
    uint32_t grace_s;    /* Seconds left in the countdown */
    uint32_t locked_s;   /* Too many wrong codes: seconds to wait */
} rlp_destruct_status_t;

typedef struct {
    bool    remote, decoy, card, disable, dead_lock, lock_start; /* As in the status */
    uint8_t days;
} rlp_destruct_cfg_t;

/* After NVS is ready, before the first screen. */
void rlp_destruct_init(void);
void rlp_destruct_get(rlp_destruct_status_t *out);

/* Results of the functions with a code:
 *   ESP_ERR_INVALID_ARG    not 6 to 12 digits, or one digit repeated
 *   ESP_ERR_INVALID_CRC    wrong code
 *   ESP_ERR_INVALID_STATE  locked after 5 wrong codes, see locked_s
 *   ESP_ERR_NOT_FOUND      no code set yet
 *   ESP_ERR_NOT_ALLOWED    not allowed over the web page */

/* First code. Refused with ESP_ERR_INVALID_STATE when there is one. Screen only. */
esp_err_t rlp_destruct_set_code(const char *code);
/* Turns everything off and forgets the code. Screen only. */
esp_err_t rlp_destruct_clear(const char *code);
/* All settings at once. Also counts as a check-in. Screen only. */
esp_err_t rlp_destruct_config(const char *code, const rlp_destruct_cfg_t *cfg);
/* "I am here": the time starts again. */
esp_err_t rlp_destruct_check_in(const char *code);
/* Erase now. from_web: only when remote is on. It starts a second later. */
esp_err_t rlp_destruct_fire(const char *code, bool from_web);

/* Needs no code, only that there is one. Stays over restarts and power cuts. */
esp_err_t rlp_destruct_lock(void);
/* Also counts as a check-in. */
esp_err_t rlp_destruct_unlock(const char *code);
bool rlp_destruct_is_locked(void);

/* Called by the UI task. True: erase now with rlp_sys_self_destruct() and the choices in the status. */
bool rlp_destruct_poll(void);
