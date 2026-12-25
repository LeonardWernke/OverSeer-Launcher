/*
 * Return to the launcher after the reset button or a power cycle.
 *
 * Most third-party apps (all Arduino ones) mark themselves valid at start, so the normal
 * rollback never brings the launcher back. On a power-on reset, when the selected slot holds
 * another app and the other slot holds a launcher, this selects the launcher again.
 *
 * This can be switched off (Settings > Start-up > RESET button). The app then stays selected, and
 * BOOT within two seconds after the reset leads back to the launcher. The green light shows when.
 * BOOT must not be held during the reset itself: that starts the chip's USB download mode.
 *
 * Software restarts and deep-sleep wake-ups stay in the app. When both slots hold a launcher
 * nothing is changed, so the normal update rollback keeps working.
 *
 * An app that restarts again and again within seconds has crashed: the launcher is selected and
 * finds a note in an RTC register. The bootloader cannot tell a crash from a wanted restart, so
 * it goes by the number and speed of the restarts.
 *
 * It also repairs the partition table. The launcher rewrites the table for apps that bring data
 * partitions; if power fails during that write, the table below is put back and the launcher,
 * which never moves, starts and finishes the job.
 */
#include <stdbool.h>
#include <string.h>
#include "sdkconfig.h"
#include "bootloader_common.h"
#include "bootloader_config.h"
#include "bootloader_flash_priv.h"
#include "bootloader_utility.h"
#include "esp_app_desc.h"
#include "esp_flash_partitions.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_rom_gpio.h"
#include "esp_rom_md5.h"
#include "esp_rom_sys.h"
#include "soc/gpio_reg.h"
#include "soc/io_mux_reg.h"
#include "soc/rtc.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/reset_reasons.h"

/* Second name: launchers from before the rename */
static const char *const LAUNCHER_NAMES[] = { "overseer", "rl_phantom_24" };

/* Same content as partitions/partitions_overseer_4mb.csv or partitions_overseer_16mb.csv */
#if CONFIG_ESPTOOLPY_FLASHSIZE_16MB
#define APP_SPACE_SIZE 0xE90000
#else
#define APP_SPACE_SIZE 0x290000
#endif
#define PART(t, s, off, len, name) \
    { .magic = ESP_PARTITION_MAGIC, .type = (t), .subtype = (s), .pos = { (off), (len) }, .label = name }
static const esp_partition_info_t DEFAULT_TABLE[] = {
    PART(PART_TYPE_DATA, PART_SUBTYPE_DATA_WIFI, 0x9000, 0x4000, "nvs"),
    PART(PART_TYPE_DATA, PART_SUBTYPE_DATA_RF, 0xD000, 0x1000, "phy_init"),
    PART(PART_TYPE_DATA, PART_SUBTYPE_DATA_OTA, 0xE000, 0x2000, "otadata"),
    PART(PART_TYPE_APP, PART_SUBTYPE_OTA_FLAG, 0x10000, 0x150000, "ota_0"),
    PART(PART_TYPE_APP, PART_SUBTYPE_OTA_FLAG + 1, 0x170000, APP_SPACE_SIZE, "ota_1"),
    PART(PART_TYPE_DATA, 0x82, 0x160000, 0x10000, "seerfs"),
};

static const char *TAG = "rlp_return";

/* This register keeps its value over restarts and has no use in ESP-IDF. The launcher knows the
 * values too (update_manager.c). Bits: 31-24 mark, 23-20 number of quick starts, 19-0 time. */
#define NOTE_REG       RTC_CNTL_STORE0_REG
#define NOTE_COUNTING  0xC7U
#define NOTE_STOPPED   0xC8000000U
#define TIME_MASK      0xFFFFFU
#define QUICK_UNITS    23U /* About 20 s; one unit is 2^17 ticks of the 150 kHz clock */
#define QUICK_LIMIT    5U  /* The start by the launcher and four restarts */

/* Written by the launcher (update_manager.c), followed by its inverse */
#define STAY_ADDR      0xD000U
#define STAY_MARK      0x59415453U
#define BOOT_PIN       0U
#if CONFIG_IDF_TARGET_ESP32 && !CONFIG_RLP_HEADLESS
#define GREEN_LED_PIN  16U /* On at low level. The supported ESP32-S3 boards have no such light, and on a board
                            * without a screen this pin may be anything */
#endif
#define BOOT_WAIT_MS   2000U
#define BOOT_HELD_MS   40U
#define BOOT_RELEASE_MS 5000U

void bootloader_hooks_include(void) {}

static bool reset_stays_in_app(void) {
    uint32_t m[2] = {0};
    return bootloader_flash_read(STAY_ADDR, m, sizeof(m), false) == ESP_OK && m[0] == STAY_MARK && m[1] == ~STAY_MARK;
}

static bool boot_button_pressed(void) {
    esp_rom_gpio_pad_select_gpio(BOOT_PIN);
    PIN_INPUT_ENABLE(IO_MUX_GPIO0_REG);
    esp_rom_gpio_pad_pullup_only(BOOT_PIN);
#ifdef GREEN_LED_PIN
    esp_rom_gpio_pad_select_gpio(GREEN_LED_PIN);
    REG_WRITE(GPIO_OUT_W1TC_REG, 1U << GREEN_LED_PIN);
    REG_WRITE(GPIO_ENABLE_W1TS_REG, 1U << GREEN_LED_PIN);
#endif
    uint32_t held = 0;
    for (uint32_t ms = 0; ms < BOOT_WAIT_MS && held < BOOT_HELD_MS; ms += 5U) {
        esp_rom_delay_us(5000);
        held = (REG_READ(GPIO_IN_REG) & (1U << BOOT_PIN)) == 0U ? held + 5U : 0U;
    }
#ifdef GREEN_LED_PIN
    REG_WRITE(GPIO_ENABLE_W1TC_REG, 1U << GREEN_LED_PIN);
#endif
    /* The launcher takes a held BOOT button as the wish for Recovery: wait until it is released. */
    for (uint32_t ms = 0; held >= BOOT_HELD_MS && ms < BOOT_RELEASE_MS; ms += 5U) {
        if ((REG_READ(GPIO_IN_REG) & (1U << BOOT_PIN)) != 0U) break;
        esp_rom_delay_us(5000);
    }
    return held >= BOOT_HELD_MS;
}

static bool slot_is_launcher(const esp_partition_pos_t *slot) {
    uint32_t magic = 0;
    esp_app_desc_t desc;
    const uint32_t desc_addr = slot->offset + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
    if (bootloader_flash_read(slot->offset, &magic, sizeof(magic), false) != ESP_OK ||
        (magic & 0xFFU) != ESP_IMAGE_HEADER_MAGIC ||
        bootloader_flash_read(desc_addr, &desc, sizeof(desc), false) != ESP_OK) {
        return false;
    }
    if (desc.magic_word != ESP_APP_DESC_MAGIC_WORD) return false;
    for (size_t i = 0; i < sizeof(LAUNCHER_NAMES) / sizeof(LAUNCHER_NAMES[0]); ++i) {
        if (strncmp(desc.project_name, LAUNCHER_NAMES[i], sizeof(desc.project_name)) == 0) return true;
    }
    return false;
}

/* The bootloader accepts a table without a checksum, but the app does not start with one. */
static bool table_has_checksum(void) {
    for (uint32_t i = 0; i < ESP_PARTITION_TABLE_MAX_ENTRIES; ++i) {
        uint32_t head = 0;
        if (bootloader_flash_read(ESP_PARTITION_TABLE_OFFSET + i * sizeof(esp_partition_info_t),
                                  &head, sizeof(head), false) != ESP_OK) {
            return true; /* Unreadable is not proof of damage: do not erase */
        }
        if ((head & 0xFFFFU) == ESP_PARTITION_MAGIC_MD5) return true;
        if ((head & 0xFFFFU) != ESP_PARTITION_MAGIC) return false;
    }
    return false;
}

static bool restore_default_table(void) {
    uint8_t md5_entry[sizeof(esp_partition_info_t)] = {0};
    md5_context_t c;
    *(uint16_t *)md5_entry = ESP_PARTITION_MAGIC_MD5;
    esp_rom_md5_init(&c);
    esp_rom_md5_update(&c, DEFAULT_TABLE, sizeof(DEFAULT_TABLE));
    esp_rom_md5_final(md5_entry + ESP_PARTITION_MD5_OFFSET, &c);
    /* The checksum is written last: an interrupted repair is noticed and done again. */
    return bootloader_flash_erase_sector(ESP_PARTITION_TABLE_OFFSET / FLASH_SECTOR_SIZE) == ESP_OK &&
           bootloader_flash_write(ESP_PARTITION_TABLE_OFFSET, (void *)DEFAULT_TABLE, sizeof(DEFAULT_TABLE), false) == ESP_OK &&
           bootloader_flash_write(ESP_PARTITION_TABLE_OFFSET + sizeof(DEFAULT_TABLE), md5_entry, sizeof(md5_entry), false) == ESP_OK;
}

static bool app_keeps_restarting(void) {
    const uint32_t old = REG_READ(NOTE_REG);
    const uint32_t now = (uint32_t)(rtc_time_get() >> 17) & TIME_MASK;
    uint32_t count = 1U;
    if ((old >> 24) == NOTE_COUNTING && ((now - (old & TIME_MASK)) & TIME_MASK) < QUICK_UNITS) {
        count = ((old >> 20) & 0xFU) + 1U;
    }
    if (count >= QUICK_LIMIT) return true;
    REG_WRITE(NOTE_REG, (NOTE_COUNTING << 24) | (count << 20) | now);
    return false;
}

void bootloader_after_init(void) {
    bootloader_state_t bs = {0};
    if (!bootloader_utility_load_partition_table(&bs) || !table_has_checksum()) {
        ESP_LOGW(TAG, "Partition table damaged: restoring the default");
        memset(&bs, 0, sizeof(bs));
        if (!restore_default_table() || !bootloader_utility_load_partition_table(&bs)) return;
    }
    const soc_reset_reason_t reason = esp_rom_get_reset_reason(0);
    const bool power_on = reason == RESET_REASON_CHIP_POWER_ON;
    if (power_on || reason == RESET_REASON_CORE_DEEP_SLEEP) REG_WRITE(NOTE_REG, 0);
    if (reason == RESET_REASON_CORE_DEEP_SLEEP) return;

    esp_ota_select_entry_t ota[2];
    if (bs.app_count != 2 ||
        bs.ota_info.size < 2 * FLASH_SECTOR_SIZE ||
        bootloader_flash_read(bs.ota_info.offset, &ota[0], sizeof(ota[0]), false) != ESP_OK ||
        bootloader_flash_read(bs.ota_info.offset + FLASH_SECTOR_SIZE, &ota[1], sizeof(ota[1]), false) != ESP_OK) {
        return;
    }
    const int active = bootloader_common_get_active_otadata(ota);
    if (active < 0) return; /* Nothing selected: the bootloader starts the first slot */

    const uint32_t cur = (ota[active].ota_seq - 1U) % 2U;
    const uint32_t other = cur ^ 1U;
    if (slot_is_launcher(&bs.ota[cur]) || !slot_is_launcher(&bs.ota[other])) return;
    if (power_on && reset_stays_in_app() && !boot_button_pressed()) return;
    if (!power_on && !app_keeps_restarting()) return;

    /* The next sequence number selects the other slot. It goes into the unused sector, so a
     * power loss here leaves the old selection intact and the next power-on tries again. */
    esp_ota_select_entry_t sel;
    memset(&sel, 0xFF, sizeof(sel));
    sel.ota_seq = ota[active].ota_seq + 1U;
    sel.ota_state = ESP_OTA_IMG_VALID;
    sel.crc = bootloader_common_ota_select_crc(&sel);
    const uint32_t sector = bs.ota_info.offset / FLASH_SECTOR_SIZE + (uint32_t)(active ^ 1);
    if (bootloader_flash_erase_sector(sector) != ESP_OK ||
        bootloader_flash_write(sector * FLASH_SECTOR_SIZE, &sel, sizeof(sel), false) != ESP_OK) {
        ESP_LOGE(TAG, "Could not select the launcher");
        return;
    }
    if (!power_on) REG_WRITE(NOTE_REG, NOTE_STOPPED);
    ESP_LOGI(TAG, "%s: back to the launcher in slot %u",
             power_on ? "Power-on reset" : "The app keeps crashing", (unsigned)other);
}
