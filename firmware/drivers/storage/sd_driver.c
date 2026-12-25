#include "storage/sd_driver.h"

#include <stdlib.h>
#include "board.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

#define MAX_FILES 8 /* Two downloads run beside an install */

static sdmmc_card_t *s_card = NULL;
static const char   *s_mount = "/sdcard";

static bool reads_well(void) {
    const size_t n = 8;
    uint8_t *buf = heap_caps_malloc(n * 512U, MALLOC_CAP_DMA);
    if (!buf) return true;
    bool ok = true;
    for (uint32_t at = 0; at < 128U && ok; at += n) ok = sdmmc_read_sectors(s_card, buf, at, n) == ESP_OK;
    free(buf);
    return ok;
}

static esp_err_t mount_card(const char *mount_point, bool make_fs) {
    if (s_card) return ESP_OK;
    s_mount = mount_point ? mount_point : "/sdcard";

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = RLP_SD_SPI_HOST;

    spi_bus_config_t bus_cfg = {
        .mosi_io_num = RLP_SD_PIN_MOSI,
        .miso_io_num = RLP_SD_PIN_MISO,
        .sclk_io_num = RLP_SD_PIN_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        /* On some boards the display uses the same wires, and this comes first. */
        .max_transfer_sz = RLP_LCD_MAX_WIDTH * 24 * 2 + 16,
    };
    esp_err_t err = spi_bus_initialize(host.slot, &bus_cfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    sdspi_device_config_t slot_cfg = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_cfg.gpio_cs = RLP_SD_PIN_CS;
    slot_cfg.host_id = host.slot;

    esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = make_fs,
        .max_files = MAX_FILES,
        .allocation_unit_size = 16 * 1024,
    };

    /* Reads and writes carry a checksum, so a wire that is too bad for a speed shows as an error. */
    static const uint16_t khz[] = {20000, 10000, 4000};
    for (size_t i = 0; i < sizeof(khz) / sizeof(khz[0]); ++i) {
        host.max_freq_khz = khz[i];
        err = esp_vfs_fat_sdspi_mount(s_mount, &host, &slot_cfg, &mount_cfg, &s_card);
        if (err == ESP_OK && reads_well()) return ESP_OK;
        if (err == ESP_OK) {
            esp_vfs_fat_sdcard_unmount(s_mount, s_card);
            err = ESP_ERR_INVALID_CRC;
        }
        s_card = NULL;
        if (err == ESP_ERR_TIMEOUT) break; /* No card */
    }
    return err;
}

esp_err_t rlp_sd_mount(const char *mount_point) { return mount_card(mount_point, false); }

#define ERASE_STEP 131072U /* Sectors: 64 MB. One step stays far below the watchdog time */

/* An erased card reads as all zeros or all ones. */
static bool reads_blank(uint32_t sector, uint8_t *buf) {
    if (sdmmc_read_sectors(s_card, buf, sector, 1) != ESP_OK) return false;
    for (size_t i = 0; i < 512U; ++i) {
        if (buf[i] != buf[0] || (buf[i] != 0x00U && buf[i] != 0xFFU)) return false;
    }
    return true;
}

static bool erase_sectors(uint32_t first, uint32_t count, void (*tick)(void)) {
    uint8_t *buf = heap_caps_malloc(512U, MALLOC_CAP_DMA);
    if (!buf) return false;
    bool ok = true;
    while (count > 0U && ok) {
        const uint32_t n = count < ERASE_STEP ? count : ERASE_STEP;
        ok = sdmmc_erase_sectors(s_card, first, n, SDMMC_ERASE_ARG) == ESP_OK &&
             reads_blank(first, buf) && reads_blank(first + n / 2U, buf) && reads_blank(first + n - 1U, buf);
        first += n;
        count -= n;
        if (tick) tick();
    }
    free(buf);
    return ok;
}

esp_err_t rlp_sd_erase_all(const char *mount_point, void (*tick)(void)) {
    esp_err_t err = mount_card(mount_point, true);
    if (err != ESP_OK) return err;
    const bool blank = erase_sectors(0, (uint32_t)s_card->csd.capacity, tick);
    /* Larger units on large cards: the lists of a 64 GB card would take a minute to write otherwise. */
    esp_vfs_fat_mount_config_t cfg = VFS_FAT_MOUNT_DEFAULT_CONFIG();
    cfg.max_files = MAX_FILES;
    cfg.allocation_unit_size = (uint32_t)s_card->csd.capacity > 0x4000000U ? 32U * 1024U : 16U * 1024U;
    err = esp_vfs_fat_sdcard_format_cfg(s_mount, s_card, &cfg);
    if (tick) tick();
    return err != ESP_OK ? err : blank ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

void rlp_sd_unmount(void) {
    if (s_card) {
        esp_vfs_fat_sdcard_unmount(s_mount, s_card);
        s_card = NULL;
    }
}

void rlp_sd_get_space_mb(uint32_t *out_total_mb, uint32_t *out_free_mb) {
    if (!s_card) {
        if (out_total_mb) *out_total_mb = 0;
        if (out_free_mb) *out_free_mb = 0;
        return;
    }
    uint64_t total_b = 0, free_b = 0;
    if (esp_vfs_fat_info(s_mount, &total_b, &free_b) == ESP_OK) {
        if (out_total_mb) *out_total_mb = (uint32_t)(total_b / (1024ULL * 1024ULL));
        if (out_free_mb) *out_free_mb = (uint32_t)(free_b / (1024ULL * 1024ULL));
        return;
    }
    uint64_t total = (uint64_t)s_card->csd.capacity * s_card->csd.sector_size;
    if (out_total_mb) *out_total_mb = (uint32_t)(total / (1024ULL * 1024ULL));
    if (out_free_mb) *out_free_mb = 0;
}
