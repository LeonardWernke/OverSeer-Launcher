#include "hardware_manager/hardware_manager.h"

#include <stdio.h>
#include <string.h>
#include "board.h"
#include "hardware_manager/board_find.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "logging_manager/logging_manager.h"

#define RLP_GPIO_MAX GPIO_NUM_MAX

static rlp_hw_info_t s_info;
static const char *s_gpio_owners[RLP_GPIO_MAX];
static adc_oneshot_unit_handle_t s_adc = NULL;

esp_err_t rlp_hw_init(void) {
    memset(&s_info, 0, sizeof(s_info));
    memset(s_gpio_owners, 0, sizeof(s_gpio_owners));

    snprintf(s_info.hw_id, sizeof(s_info.hw_id), "%s", RLP_HW_COMPAT_ID);

    esp_chip_info_t chip = {0};
    esp_chip_info(&chip);
    snprintf(s_info.chip_model, sizeof(s_info.chip_model),
             (chip.model == CHIP_ESP32) ? "ESP32" : (chip.model == CHIP_ESP32S3) ? "ESP32-S3" : "ESP32-OTHER");
    s_info.chip_revision = chip.revision;
    s_info.cores = chip.cores;
    s_info.cpu_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
    s_info.has_psram = (RLP_HAS_PSRAM != 0);
    s_info.has_battery_adc = (RLP_HAS_BATTERY_ADC != 0);
    s_info.reset_reason = (int)esp_reset_reason();

    uint32_t flash_sz = 0;
    if (esp_flash_get_size(NULL, &flash_sz) == ESP_OK) {
        s_info.flash_bytes = flash_sz;
    }
    esp_read_mac(s_info.mac, ESP_MAC_WIFI_STA);

    rlp_board_probe();
    for (size_t i = 0; i < sizeof(g_board.high) / sizeof(g_board.high[0]); ++i) {
        if (g_board.high[i] < 0) continue;
        gpio_set_level(g_board.high[i], 1);
        gpio_set_direction(g_board.high[i], GPIO_MODE_OUTPUT);
    }

    /* BOOT button */
    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << RLP_BOOT_BTN_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&btn_cfg);

#if RLP_LED_R_GPIO >= 0
    /* Common-anode RGB LED (HIGH = OFF) */
    gpio_config_t led_cfg = {
        .pin_bit_mask = (1ULL << RLP_LED_R_GPIO) | (1ULL << RLP_LED_G_GPIO) | (1ULL << RLP_LED_B_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&led_cfg);
    rlp_hw_set_rgb(false, false, false);
    gpio_hold_dis(RLP_LED_R_GPIO); /* See rlp_hw_hold_rgb_off() */
    gpio_hold_dis(RLP_LED_G_GPIO);
    gpio_hold_dis(RLP_LED_B_GPIO);
#endif

#if RLP_LDR_GPIO >= 0
    /* LDR light sensor (GPIO 34 = ADC1_CH6) */
    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = ADC_UNIT_1,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    if (adc_oneshot_new_unit(&unit_cfg, &s_adc) == ESP_OK) {
        adc_oneshot_chan_cfg_t ch_cfg = {
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_DEFAULT,
        };
        adc_oneshot_config_channel(s_adc, ADC_CHANNEL_6, &ch_cfg);
    }
#endif

    rlp_log_event(RLP_LOG_INFO, "hw", "%s rev%u.%u %ucores @%luMHz Flash=%luMB rst=%s",
                  s_info.chip_model, s_info.chip_revision / 100, s_info.chip_revision % 100,
                  s_info.cores, (unsigned long)s_info.cpu_mhz,
                  (unsigned long)(s_info.flash_bytes / (1024 * 1024)),
                  rlp_hw_reset_reason_str(s_info.reset_reason));
    return ESP_OK;
}

void rlp_hw_reserve_pins(void) {
    rlp_hw_gpio_reserve(RLP_LCD_PIN_MISO, "lcd/touch");
    rlp_hw_gpio_reserve(RLP_LCD_PIN_MOSI, "lcd/touch");
    rlp_hw_gpio_reserve(RLP_LCD_PIN_SCLK, "lcd/touch");
    rlp_hw_gpio_reserve(RLP_LCD_PIN_CS, "lcd");
    rlp_hw_gpio_reserve(RLP_LCD_PIN_DC, "lcd");
    rlp_hw_gpio_reserve(g_board.light[0], "backlight");
    rlp_hw_gpio_reserve(g_board.light[1], "backlight");
    if (g_board.touch >= RLP_TOUCH_CST8XX) {
        rlp_hw_gpio_reserve(g_board.sda, "touch");
        rlp_hw_gpio_reserve(g_board.scl, "touch");
        rlp_hw_gpio_reserve(g_board.rst, "touch");
        rlp_hw_gpio_reserve(g_board.irq, "touch");
    } else if (g_board.touch != RLP_TOUCH_NONE) {
        rlp_hw_gpio_reserve(RLP_TOUCH_PIN_CS, "touch");
        rlp_hw_gpio_reserve(RLP_TOUCH_PIN_IRQ, "touch");
        if (g_board.touch == RLP_TOUCH_XPT_OWN) {
            rlp_hw_gpio_reserve(RLP_TOUCH_PIN_SCLK, "touch");
            rlp_hw_gpio_reserve(RLP_TOUCH_PIN_MOSI, "touch");
            rlp_hw_gpio_reserve(RLP_TOUCH_PIN_MISO, "touch");
        }
    }
    rlp_hw_gpio_reserve(RLP_SD_PIN_SCK, "sd");
    rlp_hw_gpio_reserve(RLP_SD_PIN_MISO, "sd");
    rlp_hw_gpio_reserve(RLP_SD_PIN_MOSI, "sd");
    rlp_hw_gpio_reserve(RLP_SD_PIN_CS, "sd");
    rlp_hw_gpio_reserve(RLP_LED_R_GPIO, "rgb_led");
    rlp_hw_gpio_reserve(RLP_LED_G_GPIO, "rgb_led");
    rlp_hw_gpio_reserve(RLP_LED_B_GPIO, "rgb_led");
    rlp_hw_gpio_reserve(RLP_LDR_GPIO, "ldr");
    rlp_hw_gpio_reserve(RLP_SPEAKER_GPIO, "speaker");
    rlp_hw_gpio_reserve(RLP_BOOT_BTN_GPIO, "boot_btn");
}

const rlp_hw_info_t *rlp_hw_get_info(void) {
    return &s_info;
}

bool rlp_hw_is_compatible(const char *expected_hw_id, char *out_reason, unsigned reason_len) {
    if (!expected_hw_id || strcmp(expected_hw_id, s_info.hw_id) != 0) {
        if (out_reason) snprintf(out_reason, reason_len, "HW ID mismatch (%s != %s)",
                                 expected_hw_id ? expected_hw_id : "null", s_info.hw_id);
        return false;
    }
    if (s_info.flash_bytes < RLP_FLASH_EXPECTED_BYTES) {
        if (out_reason) snprintf(out_reason, reason_len, "Flash too small (%lu < %u)",
                                 (unsigned long)s_info.flash_bytes, RLP_FLASH_EXPECTED_BYTES);
        return false;
    }
    return true;
}

void rlp_hw_set_rgb(bool r, bool g, bool b) {
#if RLP_LED_R_GPIO >= 0
    gpio_set_level(RLP_LED_R_GPIO, r ? 0 : 1);
    gpio_set_level(RLP_LED_G_GPIO, g ? 0 : 1);
    gpio_set_level(RLP_LED_B_GPIO, b ? 0 : 1);
#else
    (void)r; (void)g; (void)b;
#endif
}

void rlp_hw_hold_rgb_off(void) {
#if RLP_LED_R_GPIO >= 0
    rlp_hw_set_rgb(false, false, false);
    gpio_hold_en(RLP_LED_R_GPIO);
    gpio_hold_en(RLP_LED_G_GPIO);
    gpio_hold_en(RLP_LED_B_GPIO);
#endif
}

int rlp_hw_read_ldr_raw(void) {
    int val = -1;
    if (s_adc && adc_oneshot_read(s_adc, ADC_CHANNEL_6, &val) == ESP_OK) {
        return val;
    }
    return -1;
}

bool rlp_hw_boot_btn_pressed(void) {
    return gpio_get_level(RLP_BOOT_BTN_GPIO) == 0;
}

const char *rlp_hw_reset_reason_str(int reason) {
    switch ((esp_reset_reason_t)reason) {
        case ESP_RST_POWERON:  return "POWERON";
        case ESP_RST_SW:       return "SW";
        case ESP_RST_PANIC:    return "PANIC";
        case ESP_RST_INT_WDT:  return "INT_WDT";
        case ESP_RST_TASK_WDT: return "TASK_WDT";
        case ESP_RST_WDT:      return "WDT";
        case ESP_RST_BROWNOUT: return "BROWNOUT";
        default:               return "OTHER";
    }
}

bool rlp_hw_gpio_reserve(int gpio, const char *owner) {
    if (gpio < 0 || gpio >= RLP_GPIO_MAX || !owner) return false;
    if (s_gpio_owners[gpio] != NULL) return false;
    s_gpio_owners[gpio] = owner;
    return true;
}

const char *rlp_hw_gpio_owner(int gpio) {
    if (gpio < 0 || gpio >= RLP_GPIO_MAX) return NULL;
    return s_gpio_owners[gpio];
}

int rlp_hw_i2c_scan(int sda, int scl, uint8_t *out_addrs, int max_addrs) {
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = sda,
        .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus = NULL;
    if (i2c_new_master_bus(&bus_cfg, &bus) != ESP_OK) return -1;
    int found = 0;
    for (uint8_t addr = 0x08; addr < 0x78 && found < max_addrs; ++addr) {
        if (i2c_master_probe(bus, addr, 40) == ESP_OK) {
            out_addrs[found++] = addr;
        }
    }
    i2c_del_master_bus(bus);
    return found;
}
