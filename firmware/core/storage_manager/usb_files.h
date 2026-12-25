#pragma once
/* The files on the SD card for a computer on the USB cable: the web installer, site/files.js. It starts with the
 * line "files". A board with a screen asks there first. Without a screen, whoever has the cable has the console, too. */
#include <stdbool.h>

typedef enum { RLP_USBF_OFF = 0, RLP_USBF_ASKING, RLP_USBF_ON, RLP_USBF_REFUSED } rlp_usbf_state_t;

rlp_usbf_state_t rlp_usbf_state(void);
/* Answers "@ok" or "@no" on the line. asks: rlp_usbf_allow() must follow. */
void rlp_usbf_start(bool asks);
void rlp_usbf_allow(bool yes);
void rlp_usbf_stop(void);
/* Only for boards with a screen, where nobody else reads the line: looks for "files". */
void rlp_usbf_poll(void);
