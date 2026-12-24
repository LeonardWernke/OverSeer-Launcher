#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    uint16_t raw_x;
    uint16_t raw_y;
    uint16_t z1;
    uint16_t z2;
    int      pressure;
    int      irq_level;
} rlp_touch_diag_t;

esp_err_t rlp_touch_init(void);
bool      rlp_touch_read(int16_t *out_x, int16_t *out_y);
bool      rlp_touch_is_down(void); /* What rlp_touch_read() saw last. Does not use the bus */
void      rlp_touch_set_transform(const uint16_t cal[4], bool inv_x, bool inv_y, bool swap_xy);
/* Real 4-corner calibration using actual user taps (waits for BOOT release, new press skips). */
bool      rlp_touch_run_calibration(uint16_t out_cal[4], bool *out_swap_xy,
                                    bool *out_inv_x, bool *out_inv_y);
/* Run 4-corner calibration, store accepted result into NVS config, and save. */
bool      rlp_touch_calibrate_and_save(void);
