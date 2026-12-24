#pragma once
/* LVGL reads the time with millis() (CONFIG_LV_TICK_CUSTOM). */
#include <stdint.h>
#include "esp_timer.h"

static inline uint32_t millis(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
