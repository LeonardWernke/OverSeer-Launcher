#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* Capacitive touch chips on I2C: CST8xx, FT6x36 and GT911 (RLP_TOUCH_CAP in the board header). */
esp_err_t rlp_cap_init(void);
/* First finger, in the chip's own coordinates. False: no finger. Main task only. */
bool      rlp_cap_read(uint16_t *x, uint16_t *y);
