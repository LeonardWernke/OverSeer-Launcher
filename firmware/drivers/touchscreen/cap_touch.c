#include "touchscreen/cap_touch.h"

#include "board.h"

#if RLP_TOUCH_CAP
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"

#define WAIT_MS 20

static i2c_master_dev_handle_t s_dev = NULL;

static void pin_out(int pin, int level) {
    if (pin < 0) return;
    gpio_set_level(pin, level);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
}

static void reset_chip(void) {
    /* INT low during the reset gives the GT911 the address 0x5D. */
    if (RLP_TOUCH_CAP == RLP_TOUCH_GT911 && RLP_TOUCH_PIN_RST >= 0) pin_out(RLP_TOUCH_PIN_INT, 0);
    pin_out(RLP_TOUCH_PIN_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(12));
    pin_out(RLP_TOUCH_PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(8));
    if (RLP_TOUCH_PIN_INT >= 0) gpio_set_direction(RLP_TOUCH_PIN_INT, GPIO_MODE_INPUT);
    vTaskDelay(pdMS_TO_TICKS(120));
}

esp_err_t rlp_cap_init(void) {
#if RLP_TOUCH_CAP == RLP_TOUCH_GT911
    static const uint8_t kAddr[] = { 0x5D, 0x14 };
#elif RLP_TOUCH_CAP == RLP_TOUCH_FT6X36
    static const uint8_t kAddr[] = { 0x38 };
#else
    static const uint8_t kAddr[] = { 0x15 };
#endif
    reset_chip();
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_1,
        .sda_io_num = RLP_TOUCH_PIN_SDA,
        .scl_io_num = RLP_TOUCH_PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus = NULL;
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &bus);
    if (err != ESP_OK) return err;
    uint8_t addr = kAddr[0];
    bool found = false;
    for (size_t i = 0; i < sizeof(kAddr) && !found; ++i) {
        found = i2c_master_probe(bus, kAddr[i], WAIT_MS) == ESP_OK;
        if (found) addr = kAddr[i];
    }
    /* A sleeping CST8xx does not answer until it is touched. */
    if (!found && RLP_TOUCH_CAP != RLP_TOUCH_CST8XX) {
        rlp_log_event(RLP_LOG_ERR, "touch", "No answer from the touch chip");
        i2c_del_master_bus(bus);
        return ESP_ERR_NOT_FOUND;
    }
    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 400000,
    };
    err = i2c_master_bus_add_device(bus, &dev_cfg, &s_dev);
#if RLP_TOUCH_CAP == RLP_TOUCH_CST8XX
    if (err == ESP_OK) {
        const uint8_t stay_awake[2] = { 0xFE, 0x01 };
        i2c_master_transmit(s_dev, stay_awake, sizeof(stay_awake), WAIT_MS);
    }
#endif
    rlp_log_event(RLP_LOG_INFO, "touch", "Touch chip at 0x%02X%s", addr, found ? "" : " (asleep)");
    return err;
}

#if RLP_TOUCH_CAP == RLP_TOUCH_GT911
bool rlp_cap_read(uint16_t *x, uint16_t *y) {
    static uint16_t last_x, last_y;
    static bool     down;
    static int64_t  seen_us;
    if (!s_dev) return false;
    const uint8_t reg[2] = { 0x81, 0x4E };
    uint8_t d[6] = {0}; /* Status, number of the finger, x, y */
    if (i2c_master_transmit_receive(s_dev, reg, sizeof(reg), d, sizeof(d), WAIT_MS) != ESP_OK) return false;
    const int64_t now = esp_timer_get_time();
    if (d[0] & 0x80U) {
        const uint8_t done[3] = { 0x81, 0x4E, 0x00 };
        i2c_master_transmit(s_dev, done, sizeof(done), WAIT_MS);
        down = (d[0] & 0x0FU) != 0U;
        seen_us = now;
        if (down) {
            last_x = (uint16_t)(d[2] | (d[3] << 8));
            last_y = (uint16_t)(d[4] | (d[5] << 8));
        }
    } else if (now - seen_us > 100000) {
        down = false; /* Nothing new for a long time: the chip has missed the lift */
    }
    *x = last_x;
    *y = last_y;
    return down;
}
#else
/* CST8xx and FT6x36 have the same registers from 0x02 on. */
bool rlp_cap_read(uint16_t *x, uint16_t *y) {
    if (!s_dev) return false;
    const uint8_t reg = 0x02;
    uint8_t d[5] = {0}; /* Number of fingers, x high, x low, y high, y low */
    if (i2c_master_transmit_receive(s_dev, &reg, 1, d, sizeof(d), WAIT_MS) != ESP_OK) return false;
    const uint8_t fingers = d[0] & 0x0FU;
    if (fingers == 0U || fingers > 5U) return false;
    *x = (uint16_t)(((d[1] & 0x0FU) << 8) | d[2]);
    *y = (uint16_t)(((d[3] & 0x0FU) << 8) | d[4]);
    return true;
}
#endif
#endif
