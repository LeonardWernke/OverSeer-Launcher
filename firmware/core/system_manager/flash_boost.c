#include "system_manager/flash_boost.h"

#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"

#if !CONFIG_IDF_TARGET_ESP32
/* The switch below is made for the registers of the ESP32. */
void rlp_flash_boost_start(void) {}
const char *rlp_flash_boost_str(void) { return "Standard"; }
#else
#include "bootloader_flash_config.h"
#include "esp32/rom/cache.h"
#include "esp32/rom/spi_flash.h"
#include "esp_attr.h"
#include "esp_flash.h"
#include "esp_flash_internal.h"
#include "esp_private/cache_utils.h"
#include "esp_private/esp_cache_private.h"
#include "esp_rom_efuse.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "spi_flash_chip_driver.h"
#include "soc/io_mux_reg.h"
#include "soc/spi_reg.h"

#define CHECK_WORDS  4096U /* 16 KB of constants, read back after each switch */
#define CHECK_ROUNDS 4

extern const uint32_t _rodata_start[];

static const char *s_mode = "Standard";

/* Everything below that is IRAM_ATTR runs while flash cannot be read. */

static uint32_t IRAM_ATTR sum_flash(void) {
    uint32_t h = 2166136261U;
    const volatile uint32_t *p = _rodata_start;
    for (uint32_t i = 0; i < CHECK_WORDS; ++i) h = (h ^ p[i]) * 16777619U;
    return h;
}

typedef struct {
    uint32_t ctrl, clock, user, user1, user2, clk_pad;
    uint8_t  dummy;
} spi0_regs_t;

static void IRAM_ATTR spi0_save(spi0_regs_t *r) {
    r->ctrl = READ_PERI_REG(SPI_CTRL_REG(0));
    r->clock = READ_PERI_REG(SPI_CLOCK_REG(0));
    r->user = READ_PERI_REG(SPI_USER_REG(0));
    r->user1 = READ_PERI_REG(SPI_USER1_REG(0));
    r->user2 = READ_PERI_REG(SPI_USER2_REG(0));
    r->clk_pad = READ_PERI_REG(PERIPHS_IO_MUX_SD_CLK_U);
    r->dummy = g_rom_spiflash_dummy_len_plus[0];
}

static void IRAM_ATTR spi0_restore(const spi0_regs_t *r) {
    WRITE_PERI_REG(SPI_CTRL_REG(0), r->ctrl);
    WRITE_PERI_REG(SPI_CLOCK_REG(0), r->clock);
    WRITE_PERI_REG(SPI_USER_REG(0), r->user);
    WRITE_PERI_REG(SPI_USER1_REG(0), r->user1);
    WRITE_PERI_REG(SPI_USER2_REG(0), r->user2);
    WRITE_PERI_REG(PERIPHS_IO_MUX_SD_CLK_U, r->clk_pad);
    g_rom_spiflash_dummy_len_plus[0] = r->dummy;
}

static bool IRAM_ATTR try_mode(bool quad, uint32_t want, int wp_pin, uint32_t pins) {
    spi0_regs_t old;
    int cpu = xPortGetCoreID();

    spi_flash_disable_interrupts_caches_and_other_cpu();
    spi0_save(&old);
    uint32_t ctrl1 = READ_PERI_REG(SPI_CTRL_REG(1));

    if (quad) esp_rom_spiflash_select_qio_pins((uint8_t)wp_pin, pins);
    esp_rom_spiflash_config_readmode(quad ? ESP_ROM_SPIFLASH_QIO_MODE : ESP_ROM_SPIFLASH_DIO_MODE);
    WRITE_PERI_REG(SPI_CTRL_REG(1), ctrl1); /* SPI1 (erase and write) keeps its own speed */
    SET_PERI_REG_BITS(PERIPHS_IO_MUX_SD_CLK_U, FUN_DRV, 3, FUN_DRV_S);
    g_rom_spiflash_dummy_len_plus[0] = ESP_ROM_SPIFLASH_DUMMY_LEN_PLUS_80M;
    SET_PERI_REG_BITS(SPI_USER1_REG(0), SPI_USR_ADDR_BITLEN_V,
                      quad ? SPI0_R_QIO_ADDR_BITSLEN : SPI0_R_DIO_ADDR_BITSLEN, SPI_USR_ADDR_BITLEN_S);
    SET_PERI_REG_BITS(SPI_USER1_REG(0), SPI_USR_DUMMY_CYCLELEN_V,
                      (quad ? SPI0_R_QIO_DUMMY_CYCLELEN : SPI0_R_DIO_DUMMY_CYCLELEN) +
                      ESP_ROM_SPIFLASH_DUMMY_LEN_PLUS_80M, SPI_USR_DUMMY_CYCLELEN_S);
    esp_rom_spiflash_config_clk(1, 0);

    bool ok = true;
    for (int i = 0; i < CHECK_ROUNDS && ok; ++i) {
        Cache_Flush(cpu);
        esp_cache_resume_ext_mem_cache();
        ok = (sum_flash() == want);
        esp_cache_suspend_ext_mem_cache();
    }
    if (!ok) spi0_restore(&old);
    Cache_Flush(cpu);
    spi_flash_enable_interrupts_caches_and_other_cpu();
    return ok;
}

void rlp_flash_boost_start(void) {
    /* After a crash, run at the standard speed. A bad boost must not cause a crash loop. */
    esp_reset_reason_t why = esp_reset_reason();
    if (why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT ||
        why == ESP_RST_WDT || why == ESP_RST_BROWNOUT) {
        rlp_log_event(RLP_LOG_WARN, "boot", "Flash speed: Standard (last run crashed)");
        return;
    }

    /* Quad needs a bit in the flash chip. Use it only if it is already set, never write it. */
    esp_flash_io_mode_t io = SPI_FLASH_DIO;
    bool quad_ok = esp_flash_default_chip && esp_flash_default_chip->chip_drv &&
                   esp_flash_default_chip->chip_drv->get_io_mode &&
                   esp_flash_default_chip->chip_drv->get_io_mode(esp_flash_default_chip, &io) == ESP_OK &&
                   io == SPI_FLASH_QOUT;
    int wp_pin = bootloader_flash_get_wp_pin();
    uint32_t pins = esp_rom_efuse_get_flash_gpio_info();
    uint32_t want = sum_flash();

    if (quad_ok && try_mode(true, want, wp_pin, pins)) s_mode = "QIO 80 MHz";
    else if (try_mode(false, want, wp_pin, pins)) s_mode = "DIO 80 MHz";
    rlp_log_event(RLP_LOG_INFO, "boot", "Flash speed: %s", s_mode);
}

const char *rlp_flash_boost_str(void) { return s_mode; }
#endif
