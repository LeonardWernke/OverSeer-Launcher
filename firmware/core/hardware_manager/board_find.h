#pragma once
#include <stdbool.h>
#include "board.h"

/* Looks which touch chip and which panel answer, and fills in g_board. Before any driver starts. */
void rlp_board_probe(void);
/* With the settings loaded: keeps the result, or takes the last good one if a part did not answer.
 * True: the panel is not known, and nobody has said yet which picture is right. */
bool rlp_board_settle(void);
/* The next kind of display for the question which picture is right. Fills in g_board. */
#define RLP_BOARD_TRIES 4U
void rlp_board_try(unsigned n);
/* Keeps the board that is in g_board now. */
void rlp_board_keep(void);
/* Looks for everything again at the next start. */
void rlp_board_forget(void);
/* Such as "ILI9341, XPT2046" */
const char *rlp_board_parts(void);
#if RLP_HEADLESS
/* The pins of the SD card from the settings. Before the card is mounted. */
void rlp_board_card_pins(void);
#endif
