#pragma once
/* OverSeer on a board without a screen: main_headless.c in place of main.c, a console on the USB port in
 * place of the touch screen. Who has the cable is at the board, as with the screen. */
#include <stdbool.h>

/* A wipe has failed: only the console goes on. */
bool rlp_headless_halted(void);

void rlp_console_init(void);
/* Often, from the main task. True: a command was entered since the last call. */
bool rlp_console_poll(void);

/* Starts the installed app. NULL: the restart follows. Else the reason why not. */
const char *rlp_headless_start_app(void);
void        rlp_headless_stop_countdown(void);
