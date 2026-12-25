#pragma once
/* The touch calibration of this board for apps. rlp_cal_text() and rlp_cal_add() give Tactility 0.7
 * a small file in its FAT data partition.
 * Without it Tactility takes the full range of the touch chip, and taps near the edges miss. Pure C. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    bool (*read)(void *user, uint32_t off, void *buf, size_t len);
    bool (*write)(void *user, uint32_t off, const void *buf, size_t len);
    void    *user;
    uint32_t size;
} rlp_cal_io_t;

typedef enum { RLP_CAL_OK = 0, RLP_CAL_EXISTS, RLP_CAL_NOT_FAT, RLP_CAL_FULL, RLP_CAL_IO } rlp_cal_err_t;

/* cal: raw x_min, x_max, y_min, y_max along the wide and the short side of the screen.
 * Returns the length of the text, 0: not usable. */
size_t rlp_cal_text(const uint16_t cal[4], char *out, size_t cap);

/* The two words of mon_touch in monitor/monitor.c. cal as above. inv_x, inv_y, swap: as in rlp_touch_set_transform().
 * flipped: they are for the picture that is turned by 180 degrees (rotation 3). False: not usable. */
bool rlp_cal_touch(const uint16_t cal[4], bool inv_x, bool inv_y, bool swap, bool flipped, uint32_t out[2]);

/* Adds /settings/touch-calibration.properties to a fresh FAT12 file system made for ESP-IDF wear
 * levelling. A file that is already there stays as it is. */
rlp_cal_err_t rlp_cal_add(const rlp_cal_io_t *io, const char *text, size_t len);
