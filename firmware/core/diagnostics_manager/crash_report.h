#pragma once
/* Why OverSeer or an app crashed: /storage/crash.txt has the last report, /sdcard/overseer/crash.txt all of them. */
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#define RLP_CRASH_TEXT_MAX 512U

/* First thing at the start. From then on a crash of OverSeer is noted with all details. */
void rlp_crash_init(void);
/* After the storage, the update manager and the installer are ready: writes a report if the last run ended badly.
 * Apps are other programs, so of them only the kind of the last restart is known. */
void rlp_crash_check(void);
/* A report was written at this start. app: about the app, not about OverSeer. */
bool rlp_crash_new(bool *app);
bool rlp_crash_has(void);
/* The last report. Empty text: none. */
size_t rlp_crash_read(char *out, size_t cap);
/* Deletes it, also the list on the card. */
void rlp_crash_clear(void);
