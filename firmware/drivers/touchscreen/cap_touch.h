#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

/* Capacitive touch chips on I2C: CST8xx, FT6x36 and GT911 (g_board.touch). */
esp_err_t rlp_cap_init(void);
/* First finger, in the chip's own coordinates. False: no finger. Main task only. */
bool      rlp_cap_read(uint16_t *x, uint16_t *y);
/* The bus of the touch chip, for other parts on it. NULL: not possible. Main task only. */
i2c_master_bus_handle_t rlp_cap_bus(void);
