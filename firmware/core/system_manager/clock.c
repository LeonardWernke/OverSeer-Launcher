#include "system_manager/clock.h"

#include <stdlib.h>
#include "app_manager/app_prefs.h"

void rlp_clock_apply_zone(void) {
    setenv("TZ", rlp_clock_zone(rlp_pref_get(RLP_PREF_TIME_ZONE))->tz, 1);
    tzset();
}

bool rlp_clock_now(struct tm *out) {
    time_t now = time(NULL);
    return now > 1700000000 && localtime_r(&now, out) != NULL;
}
