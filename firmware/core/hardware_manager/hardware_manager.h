#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    char     hw_id[24];
    char     chip_model[24];
    uint16_t chip_revision;
    uint8_t  cores;
    uint32_t cpu_mhz;
    uint32_t flash_bytes;
    bool     has_psram;
    bool     has_battery_adc;
    uint8_t  mac[6];
    int      reset_reason;
} rlp_hw_info_t;

esp_err_t rlp_hw_init(void);
/* Pins of the parts on the board, when it is certain which board it is */
void rlp_hw_reserve_pins(void);
const rlp_hw_info_t *rlp_hw_get_info(void);
bool rlp_hw_is_compatible(const char *expected_hw_id, char *out_reason, unsigned reason_len);
void rlp_hw_set_rgb(bool r, bool g, bool b);
/* Just before an app starts: keeps the light off, whatever the app does with its pins. Lasts over
 * software restarts until rlp_hw_init(). The RESET button and a power cut end it as well. */
void rlp_hw_hold_rgb_off(void);
int  rlp_hw_read_ldr_raw(void);
bool rlp_hw_boot_btn_pressed(void);
const char *rlp_hw_reset_reason_str(int reason);

/* Simple GPIO reservation table to prevent future module pin collisions */
bool rlp_hw_gpio_reserve(int gpio, const char *owner);
const char *rlp_hw_gpio_owner(int gpio);
int rlp_hw_i2c_scan(int sda, int scl, uint8_t *out_addrs, int max_addrs);
