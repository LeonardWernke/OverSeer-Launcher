#pragma once
#include <stdbool.h>
#include <time.h>
#include "system_manager/clock_logic.h"

/** Uses the time zone from settings. Call at start and after a change. */
void rlp_clock_apply_zone(void);

/** Local time. False until the time came from the network. */
bool rlp_clock_now(struct tm *out);
