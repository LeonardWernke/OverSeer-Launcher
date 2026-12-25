#include "touchscreen/cap_touch.h"

#include "board.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"

#define WAIT_MS 20

static i2c_master_dev_handle_t s_dev = NULL;
static i2c_master_bus_handle_t s_bus = NULL;

static void pin_out(int pin, int level) {
    if (pin < 0) return;
    gpio_set_level(pin, level);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
}

static void reset_chip(void) {
    /* INT low during the reset gives the GT911 the address 0x5D. */
    if (g_board.touch == RLP_TOUCH_GT911 && g_board.rst >= 0) pin_out(g_board.irq, 0);
    pin_out(g_board.rst, 0);
    vTaskDelay(pdMS_TO_TICKS(12));
    pin_out(g_board.rst, 1);
    vTaskDelay(pdMS_TO_TICKS(8));
    if (g_board.irq >= 0) gpio_set_direction(g_board.irq, GPIO_MODE_INPUT);
    vTaskDelay(pdMS_TO_TICKS(120));
}

i2c_master_bus_handle_t rlp_cap_bus(void) {
    if (s_bus) return s_bus;
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_1,
        .sda_io_num = g_board.sda,
        .scl_io_num = g_board.scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&bus_cfg, &s_bus) != ESP_OK) s_bus = NULL;
    return s_bus;
}

esp_err_t rlp_cap_init(void) {
    static const uint8_t kGt911[2] = { 0x5D, 0x14 }, kFt6x36[2] = { 0x38, 0x38 }, kCst8xx[2] = { 0x15, 0x15 };
    const bool cst = g_board.touch == RLP_TOUCH_CST8XX;
    const uint8_t *kAddr = cst ? kCst8xx : g_board.touch == RLP_TOUCH_FT6X36 ? kFt6x36 : kGt911;
    reset_chip();
    i2c_master_bus_handle_t bus = rlp_cap_bus();
    if (!bus) return ESP_FAIL;
    uint8_t addr = kAddr[0];
    bool found = false;
    for (size_t i = 0; i < 2U && !found; ++i) {
        found = i2c_master_probe(bus, kAddr[i], WAIT_MS) == ESP_OK;
        if (found) addr = kAddr[i];
    }
    /* A sleeping CST8xx does not answer until it is touched. */
    if (!found && !cst) {
        rlp_log_event(RLP_LOG_ERR, "touch", "No answer from the touch chip");
        return ESP_ERR_NOT_FOUND;
    }
    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 400000,
    };
    const esp_err_t err = i2c_master_bus_add_device(bus, &dev_cfg, &s_dev);
    if (err == ESP_OK && cst) {
        const uint8_t stay_awake[2] = { 0xFE, 0x01 };
        i2c_master_transmit(s_dev, stay_awake, sizeof(stay_awake), WAIT_MS);
    }
    rlp_log_event(RLP_LOG_INFO, "touch", "Touch chip at 0x%02X%s", addr, found ? "" : " (asleep)");
    return err;
}

static bool gt911_read(uint16_t *x, uint16_t *y) {
    static uint16_t last_x, last_y;
    static bool     down;
    static int64_t  seen_us;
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

/* CST8xx and FT6x36 have the same registers from 0x02 on. */
bool rlp_cap_read(uint16_t *x, uint16_t *y) {
    if (!s_dev) return false;
    if (g_board.touch == RLP_TOUCH_GT911) return gt911_read(x, y);
    const uint8_t reg = 0x02;
    uint8_t d[5] = {0}; /* Number of fingers, x high, x low, y high, y low */
    if (i2c_master_transmit_receive(s_dev, &reg, 1, d, sizeof(d), WAIT_MS) != ESP_OK) return false;
    const uint8_t fingers = d[0] & 0x0FU;
    if (fingers == 0U || fingers > 5U) return false;
    *x = (uint16_t)(((d[1] & 0x0FU) << 8) | d[2]);
    *y = (uint16_t)(((d[3] & 0x0FU) << 8) | d[4]);
    return true;
}
