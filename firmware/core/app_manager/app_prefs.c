#include "app_manager/app_prefs.h"

#include "nvs.h"

#define RLP_PREF_NVS_NS "seer_pref"

static const char *const kPrefKeys[RLP_PREF_COUNT] = {
    "autostart",
    "keep_data",
    "all_files",
    "hotspot",
    "time_zone",
    "clock_12h",
    "turn_apps",
    "private_mac",
    "auto_clock",
    "lcd_colors",
    "upright",
    "keep_apps",
    "start_eye",
    "started",
    "idle_eye",
    "app_wifi",
    "app_bt",
    "live",
    "app_led",
    "app_mon",
    "lcd_boost",
    "lcd_bus",
    "vault_idle",
    "app_touch",
    "board",
    "sd_pins",
    "boot_ctrl",
    "msg_time",
    "steady",
};

static const uint32_t kPrefDefaults[RLP_PREF_COUNT] = {
    0U, /* RLP_PREF_AUTOSTART */
    1U, /* RLP_PREF_KEEP_DATA */
    1U, /* RLP_PREF_ALL_FILES */
    0U, /* RLP_PREF_HOTSPOT */
    0U, /* RLP_PREF_TIME_ZONE */
    0U, /* RLP_PREF_CLOCK_12H */
    0U, /* RLP_PREF_TURN_APPS */
    1U, /* RLP_PREF_PRIVATE_MAC */
    1U, /* RLP_PREF_AUTO_CLOCK */
    0U, /* RLP_PREF_LCD_COLORS */
    0U, /* RLP_PREF_UPRIGHT */
    1U, /* RLP_PREF_KEEP_APPS */
    1U, /* RLP_PREF_START_EYE */
    0U, /* RLP_PREF_STARTED */
    0U, /* RLP_PREF_IDLE_EYE */
    1U, /* RLP_PREF_APP_WIFI */
    1U, /* RLP_PREF_APP_BT */
    2U, /* RLP_PREF_LIVE */
    1U, /* RLP_PREF_APP_LED */
    0U, /* RLP_PREF_APP_MON */
    1U, /* RLP_PREF_LCD_BOOST */
    0U, /* RLP_PREF_LCD_BUS */
    0U, /* RLP_PREF_VAULT_IDLE */
    0U, /* RLP_PREF_APP_TOUCH */
    0U, /* RLP_PREF_BOARD */
    0U, /* RLP_PREF_SD_PINS */
    0U, /* RLP_PREF_BOOT_CTRL */
    0U, /* RLP_PREF_MSG_TIME */
    0U, /* RLP_PREF_STEADY */
};

static uint32_t s_vals[RLP_PREF_COUNT];
static bool     s_inited = false;

void rlp_pref_init(void) {
    for (int i = 0; i < (int)RLP_PREF_COUNT; ++i) {
        s_vals[i] = kPrefDefaults[i];
    }
    nvs_handle_t h = 0;
    if (nvs_open(RLP_PREF_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        for (int i = 0; i < (int)RLP_PREF_COUNT; ++i) {
            uint32_t v = 0;
            if (nvs_get_u32(h, kPrefKeys[i], &v) == ESP_OK) {
                s_vals[i] = v;
            }
        }
        nvs_close(h);
    }
    s_inited = true;
}

uint32_t rlp_pref_get(rlp_pref_t p) {
    if ((int)p < 0 || p >= RLP_PREF_COUNT) return 0U;
    if (!s_inited) rlp_pref_init();
    return s_vals[p];
}

esp_err_t rlp_pref_set(rlp_pref_t p, uint32_t value) {
    if ((int)p < 0 || p >= RLP_PREF_COUNT) return ESP_ERR_INVALID_ARG;
    if (!s_inited) rlp_pref_init();
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_PREF_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u32(h, kPrefKeys[p], value);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) {
        s_vals[p] = value;
    }
    return err;
}
