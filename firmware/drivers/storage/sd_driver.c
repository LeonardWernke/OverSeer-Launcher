#include "storage/sd_driver.h"

#include "board.h"
#include "driver/spi_master.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

static sdmmc_card_t *s_card = NULL;
static const char   *s_mount = "/sdcard";

esp_err_t rlp_sd_mount(const char *mount_point) {
    if (s_card) return ESP_OK;
    s_mount = mount_point ? mount_point : "/sdcard";

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = RLP_SD_SPI_HOST;
    host.max_freq_khz = 4000;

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

    err = esp_vfs_fat_sdspi_mount(s_mount, &host, &slot_cfg, &mount_cfg, &s_card);
    if (err != ESP_OK) {
        s_card = NULL;
        return err;
    }
    return ESP_OK;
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
