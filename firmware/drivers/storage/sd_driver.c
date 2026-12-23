#include "storage/sd_driver.h"

#include <stdlib.h>
#include "board.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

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

esp_err_t rlp_sd_mount(const char *mount_point) {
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
        .max_transfer_sz = RLP_LCD_WIDTH * 24 * 2 + 16,
    };
    esp_err_t err = spi_bus_initialize(host.slot, &bus_cfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    sdspi_device_config_t slot_cfg = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_cfg.gpio_cs = RLP_SD_PIN_CS;
    slot_cfg.host_id = host.slot;

    esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = false,
        .max_files = 8, /* Two downloads run beside an install */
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
