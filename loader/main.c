/*
 * The loader: a small program at the end of flash, used only while a large app is installed.
 *
 * Such an app needs the space of the launcher. The launcher and the first part of the app take
 * turns in the start slot, and both have a copy on the SD card. This program swaps them:
 *
 *   Start in the launcher      -> loader writes the app and starts it
 *   RESET, power-on or a crash -> loader writes the launcher and starts it
 *
 * The loader stays selected as start program until the slot is complete and checked. After a
 * power loss it simply runs again. It has no ESP-IDF and no interrupts, runs completely in RAM
 * and takes only the low-level flash functions from ESP-IDF. The bootloader takes it for a launcher because
 * of the name in its description, so RESET always leads here.
 *
 * Build: python scripts/build_loader.py
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "board_cyd_2432s024r.h"
#include "esp_app_desc.h"
#include "esp_rom_crc.h"
#include "esp_rom_gpio.h"
#include "esp_rom_spiflash.h"
#include "esp_rom_sys.h"
#include "fat_read.h"
#include "font8.h"
#include "loader_desc.h"
#include "sha256.h"
#include "soc/dport_reg.h"
#include "soc/gpio_reg.h"
#include "soc/gpio_sig_map.h"
#include "soc/io_mux_reg.h"
#include "soc/reset_reasons.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/spi_reg.h"
#include "soc/timer_group_reg.h"

/* First in the image: the bootloader and the launcher read it. */
__attribute__((section(".desc"), used)) const esp_app_desc_t k_desc = {
    .magic_word = ESP_APP_DESC_MAGIC_WORD,
    .version = "loader 1",
    .project_name = "overseer",
    .max_efuse_blk_rev_full = 0xFFFF,
    .mmu_page_size = 16,
};
/* The bootloader wants to map some code. This is never run. */
__attribute__((section(".irom"), used)) const uint32_t k_map[4] = { 0 };

#define NOTE_REG   RTC_CNTL_STORE0_REG
#define OTADATA    0xE000U
#define BLOCK      0x10000U
#define SPI_LCD    2
#define SPI_SD     3
#define WDT_KEY    0x50D83AA1U

extern void Cache_Read_Disable_rom(int cpu);
extern void software_reset(void) __attribute__((noreturn));
extern void gpio_pad_pullup(uint32_t pin);
extern void ets_update_cpu_frequency_rom(uint32_t mhz);

static ldr_desc_t s_desc;
static fr_fs_t    s_fs;
static uint8_t    s_buf[LDR_SECTOR] __attribute__((aligned(4)));

/* ---- pins and SPI ---- */
static void pin_out(int pin, int level) {
    if (pin < 32) REG_WRITE(level ? GPIO_OUT_W1TS_REG : GPIO_OUT_W1TC_REG, 1U << pin);
    else REG_WRITE(level ? GPIO_OUT1_W1TS_REG : GPIO_OUT1_W1TC_REG, 1U << (pin - 32));
}

static void pin_mode_out(int pin, int level) {
    pin_out(pin, level);
    esp_rom_gpio_pad_select_gpio(pin);
    esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
    REG_WRITE(pin < 32 ? GPIO_ENABLE_W1TS_REG : GPIO_ENABLE1_W1TS_REG, 1U << (pin % 32));
}

static void spi_speed(int host, uint32_t div) { /* 80 MHz / div, div 2..64 or a multiple of 64 */
    uint32_t pre = 1U;
    if (div > 64U) { pre = div / 64U; div = 64U; }
    REG_WRITE(SPI_CLOCK_REG(host), ((pre - 1U) << SPI_CLKDIV_PRE_S) | ((div - 1U) << SPI_CLKCNT_N_S) |
                                   ((div / 2U - 1U) << SPI_CLKCNT_H_S) | ((div - 1U) << SPI_CLKCNT_L_S));
}

static void spi_open(int host, int clk, int mosi, int sig_clk, int sig_mosi, uint32_t div) {
    const uint32_t bit = host == SPI_LCD ? DPORT_SPI2_CLK_EN : DPORT_SPI3_CLK_EN;
    *(volatile uint32_t *)DPORT_PERIP_CLK_EN_REG |= bit;
    *(volatile uint32_t *)DPORT_PERIP_RST_EN_REG |= bit;
    *(volatile uint32_t *)DPORT_PERIP_RST_EN_REG &= ~bit;
    pin_mode_out(clk, 0);
    pin_mode_out(mosi, 1);
    esp_rom_gpio_connect_out_signal(clk, sig_clk, false, false);
    esp_rom_gpio_connect_out_signal(mosi, sig_mosi, false, false);
    REG_WRITE(SPI_CTRL_REG(host), 0);
    REG_WRITE(SPI_CTRL2_REG(host), 0);
    REG_WRITE(SPI_SLAVE_REG(host), 0);
    REG_WRITE(SPI_PIN_REG(host), SPI_CS0_DIS | SPI_CS1_DIS | SPI_CS2_DIS);
    REG_WRITE(SPI_USER_REG(host), SPI_USR_MOSI | SPI_USR_MISO | SPI_DOUTDIN);
    spi_speed(host, div);
}

/* Full duplex, up to 64 bytes. NULL out sends 0xFF. */
static void spi_xfer(int host, const uint8_t *out, uint8_t *in, uint32_t len) {
    for (uint32_t i = 0; i < len; i += 4U) {
        uint32_t w = 0xFFFFFFFFU;
        if (out) memcpy(&w, out + i, len - i < 4U ? len - i : 4U);
        REG_WRITE(SPI_W0_REG(host) + i, w);
    }
    REG_WRITE(SPI_MOSI_DLEN_REG(host), len * 8U - 1U);
    REG_WRITE(SPI_MISO_DLEN_REG(host), len * 8U - 1U);
    REG_WRITE(SPI_CMD_REG(host), SPI_USR);
    while (REG_READ(SPI_CMD_REG(host)) & SPI_USR) {}
    for (uint32_t i = 0; in && i < len; i += 4U) {
        const uint32_t w = REG_READ(SPI_W0_REG(host) + i);
        memcpy(in + i, &w, len - i < 4U ? len - i : 4U);
    }
}

/* ---- screen ---- */
/* Upright when the rotation does not change rows and columns over (bit 5) */
static bool lcd_tall(void) { return (s_desc.madctl & 0x20U) == 0U; }
static int  lcd_w(void)    { return lcd_tall() ? RLP_LCD_HEIGHT : RLP_LCD_WIDTH; }
static int  lcd_h(void)    { return lcd_tall() ? RLP_LCD_WIDTH : RLP_LCD_HEIGHT; }

static void lcd_cmd(uint8_t cmd, const uint8_t *data, uint32_t len) {
    pin_out(RLP_LCD_PIN_CS, 0);
    pin_out(RLP_LCD_PIN_DC, 0);
    spi_xfer(SPI_LCD, &cmd, NULL, 1);
    pin_out(RLP_LCD_PIN_DC, 1);
    if (len > 0U) spi_xfer(SPI_LCD, data, NULL, len);
    pin_out(RLP_LCD_PIN_CS, 1);
}

static void lcd_window(int x, int y, int w, int h) {
    const int x2 = x + w - 1, y2 = y + h - 1;
    const uint8_t cx[4] = { (uint8_t)(x >> 8), (uint8_t)x, (uint8_t)(x2 >> 8), (uint8_t)x2 };
    const uint8_t cy[4] = { (uint8_t)(y >> 8), (uint8_t)y, (uint8_t)(y2 >> 8), (uint8_t)y2 };
    lcd_cmd(0x2A, cx, 4);
    lcd_cmd(0x2B, cy, 4);
    lcd_cmd(0x2C, NULL, 0);
}

static void lcd_fill(int x, int y, int w, int h, uint16_t color) {
    uint8_t line[64];
    for (int i = 0; i < 64; i += 2) { line[i] = (uint8_t)(color >> 8); line[i + 1] = (uint8_t)color; }
    lcd_window(x, y, w, h);
    pin_out(RLP_LCD_PIN_CS, 0);
    for (int left = w * h * 2; left > 0; left -= 64) spi_xfer(SPI_LCD, line, NULL, left < 64 ? (uint32_t)left : 64U);
    pin_out(RLP_LCD_PIN_CS, 1);
}

/* 8 x 8 letters in double size */
static int lcd_text(int x, int y, const char *s, uint16_t color) {
    for (; *s != '\0' && x <= lcd_w() - 16; ++s, x += 16) {
        const uint8_t *g = k_font8[(*s >= 32 && *s < 127) ? *s - 32 : 0];
        lcd_window(x, y, 16, 16);
        pin_out(RLP_LCD_PIN_CS, 0);
        for (int row = 0; row < 16; ++row) {
            uint8_t line[32];
            for (int c = 0; c < 16; ++c) {
                const uint16_t v = (g[row / 2] >> (7 - c / 2)) & 1U ? color : s_desc.bg;
                line[2 * c] = (uint8_t)(v >> 8);
                line[2 * c + 1] = (uint8_t)v;
            }
            spi_xfer(SPI_LCD, line, NULL, 32);
        }
        pin_out(RLP_LCD_PIN_CS, 1);
    }
    return x;
}

#define LEFT (lcd_tall() ? 0 : 16) /* 15 letters fit on an upright screen */

static void lcd_line(int y, const char *s, uint16_t color) {
    const int x = lcd_text(LEFT, y, s, color);
    if (x < lcd_w()) lcd_fill(x, y, lcd_w() - x, 16, s_desc.bg);
}

static void lcd_open(void) {
    pin_mode_out(RLP_LCD_PIN_CS, 1);
    pin_mode_out(RLP_TOUCH_PIN_CS, 1); /* Shares the wires with the screen */
    pin_mode_out(RLP_LCD_PIN_DC, 1);
    spi_open(SPI_LCD, RLP_LCD_PIN_SCLK, RLP_LCD_PIN_MOSI, HSPICLK_OUT_IDX, HSPID_OUT_IDX, 4);
    lcd_cmd(0x01, NULL, 0);
    esp_rom_delay_us(120000);
#if !RLP_PANEL_ST7789
    static const uint8_t init[] = { /* Same values as firmware/drivers/display/ili9341_driver.c */
        0xCF, 3, 0x00, 0xC1, 0x30, 0xED, 4, 0x64, 0x03, 0x12, 0x81, 0xE8, 3, 0x85, 0x00, 0x78,
        0xCB, 5, 0x39, 0x2C, 0x00, 0x34, 0x02, 0xF7, 1, 0x20, 0xEA, 2, 0x00, 0x00,
        0xC0, 1, 0x10, 0xC1, 1, 0x00, 0xC5, 2, 0x30, 0x30, 0xC7, 1, 0xB7, 0xB1, 2, 0x00, 0x13,
        0xB6, 3, 0x08, 0x82, 0x27,
    };
    for (uint32_t i = 0; i + 1U < sizeof(init); i += 2U + init[i + 1U]) lcd_cmd(init[i], &init[i + 2U], init[i + 1U]);
#endif
    lcd_cmd(0x11, NULL, 0);
    esp_rom_delay_us(120000);
    const uint8_t fmt = 0x55;
    lcd_cmd(0x3A, &fmt, 1);
    lcd_cmd(RLP_PANEL_ST7789 ? 0x21 : 0x20, NULL, 0);
    lcd_cmd(0x36, &s_desc.madctl, 1);
    lcd_fill(0, 0, lcd_w(), lcd_h(), s_desc.bg);
    lcd_cmd(0x29, NULL, 0);
    pin_mode_out(RLP_TFT_BL_GPIO, 1);
    lcd_text(LEFT, 40, "// ", s_desc.accent);
    lcd_text(LEFT + 48, 40, "OverSeer", s_desc.text);
}

#define BAR_CELLS (lcd_tall() ? 13 : 16)
static int s_bar;

static void step(const char *what) {
    lcd_line(88, what, s_desc.text);
    lcd_line(120, "[", s_desc.text);
    lcd_text(LEFT + 16 + 16 * BAR_CELLS, 120, "]", s_desc.text);
    s_bar = 0;
}

static void progress(uint32_t done, uint32_t all) {
    const int n = (int)(done / 1024U * BAR_CELLS / (all / 1024U + 1U)) + 1;
    for (; s_bar < n && s_bar < BAR_CELLS; ++s_bar) lcd_text(LEFT + 16 + 16 * s_bar, 120, "#", s_desc.accent);
}

/* ---- SD card ---- */
static bool     s_card_block; /* Addresses count blocks, not bytes */
static bool     s_reading;
static uint32_t s_next_lba;
static uint32_t s_sd_div;

static uint8_t sd_byte(void) {
    uint8_t b = 0xFFU;
    spi_xfer(SPI_SD, NULL, &b, 1);
    return b;
}

static uint8_t sd_cmd(uint8_t cmd, uint32_t arg, uint8_t crc) {
    const uint8_t f[7] = { 0xFFU, (uint8_t)(0x40U | cmd), (uint8_t)(arg >> 24), (uint8_t)(arg >> 16),
                           (uint8_t)(arg >> 8), (uint8_t)arg, crc };
    spi_xfer(SPI_SD, f, NULL, 7);
    if (cmd == 12U) sd_byte();
    uint8_t r = 0xFFU;
    for (int i = 0; i < 10 && (r & 0x80U); ++i) r = sd_byte();
    return r;
}

static bool sd_ready(void) {
    for (int i = 0; i < 50000; ++i) {
        if (sd_byte() == 0xFFU) return true;
        esp_rom_delay_us(10);
    }
    return false;
}

static void sd_stop(void) {
    if (s_reading) {
        sd_cmd(12, 0, 0x61);
        sd_ready();
        s_reading = false;
    }
}

static bool sd_open(uint32_t div) {
    s_reading = false;
    pin_mode_out(RLP_SD_PIN_CS, 1);
    spi_open(SPI_SD, RLP_SD_PIN_SCK, RLP_SD_PIN_MOSI, VSPICLK_OUT_IDX, VSPID_OUT_IDX, 256); /* 312 kHz */
    esp_rom_gpio_pad_select_gpio(RLP_SD_PIN_MISO);
    gpio_pad_pullup(RLP_SD_PIN_MISO);
    PIN_INPUT_ENABLE(IO_MUX_GPIO19_REG);
    _Static_assert(RLP_SD_PIN_MISO == 19, "Set the input register for this pin");
    esp_rom_gpio_connect_in_signal(RLP_SD_PIN_MISO, VSPIQ_IN_IDX, false);

    /* The card may still be in the middle of a transfer of the last program. */
    pin_out(RLP_SD_PIN_CS, 0);
    for (int i = 0; i < 20; ++i) spi_xfer(SPI_SD, NULL, NULL, 64);
    pin_out(RLP_SD_PIN_CS, 1);
    for (int i = 0; i < 12; ++i) sd_byte();
    pin_out(RLP_SD_PIN_CS, 0);

    uint8_t r = 0xFFU;
    for (int i = 0; i < 20 && r != 1U; ++i) {
        r = sd_cmd(0, 0, 0x95);
        if (r != 1U) esp_rom_delay_us(5000);
    }
    if (r != 1U) return false;
    uint8_t v[4] = { 0 };
    const bool v2 = (sd_cmd(8, 0x1AA, 0x87) & 4U) == 0U;
    if (v2) spi_xfer(SPI_SD, NULL, v, 4);
    r = 0xFFU;
    for (int i = 0; i < 1000 && r != 0U; ++i) {
        sd_cmd(55, 0, 0x65);
        r = sd_cmd(41, v2 ? 0x40000000U : 0U, 0x77);
        if (r != 0U) esp_rom_delay_us(1000);
    }
    if (r != 0U || sd_cmd(58, 0, 0xFD) != 0U) return false;
    spi_xfer(SPI_SD, NULL, v, 4);
    s_card_block = v2 && (v[0] & 0x40U) != 0U;
    if (!s_card_block && sd_cmd(16, FR_SECTOR, 0x15) != 0U) return false;
    spi_speed(SPI_SD, div);
    s_sd_div = div;
    return true;
}

/* Sectors in a row are read as one transfer. */
static bool sd_read(uint32_t lba, uint8_t *buf) {
    if (!s_reading || lba != s_next_lba) {
        sd_stop();
        if (sd_cmd(18, s_card_block ? lba : lba * FR_SECTOR, 0xFF) != 0U) return false;
        s_reading = true;
    }
    uint8_t t = 0xFFU;
    for (int i = 0; i < 300000 && t == 0xFFU; ++i) t = sd_byte();
    if (t != 0xFEU) {
        s_reading = false;
        sd_cmd(12, 0, 0x61);
        return false;
    }
    for (uint32_t i = 0; i < FR_SECTOR; i += 64U) spi_xfer(SPI_SD, NULL, buf + i, 64);
    uint8_t crc[2];
    spi_xfer(SPI_SD, NULL, crc, 2); /* Not checked: every file has a SHA-256 */
    s_next_lba = lba + 1U;
    return true;
}

/* ---- flash ---- */
static bool flash_read(uint32_t at, void *buf, uint32_t len) {
    return esp_rom_spiflash_read(at, buf, (int32_t)len) == ESP_ROM_SPIFLASH_RESULT_OK;
}

static bool flash_write(uint32_t at, const void *buf, uint32_t len) {
    return esp_rom_spiflash_write(at, buf, (int32_t)len) == ESP_ROM_SPIFLASH_RESULT_OK;
}

static bool slot_matches(uint32_t len, const uint8_t sha[32]) {
    sha256_t s;
    uint8_t got[32];
    sha256_init(&s);
    for (uint32_t at = 0; at < len; at += LDR_SECTOR) {
        const uint32_t n = len - at < LDR_SECTOR ? len - at : LDR_SECTOR;
        if (!flash_read(LDR_SLOT_OFFSET + at, s_buf, LDR_SECTOR)) return false;
        sha256_update(&s, s_buf, n);
    }
    sha256_final(&s, got);
    return memcmp(got, sha, 32) == 0;
}

/* Reads the file from the card. With write, it goes to the start slot. */
static bool file_pass(const char *name, uint32_t len, const uint8_t sha[32], bool write) {
    fr_file_t f;
    uint32_t size = 0;
    if (len == 0U || len > LDR_HEAD_MAX || !fr_open(&s_fs, LDR_DIR, name, &f, &size) || size != len) return false;
    sha256_t s;
    uint8_t got[32];
    sha256_init(&s);
    for (uint32_t at = 0; at < len; at += LDR_SECTOR) {
        const uint32_t n = len - at < LDR_SECTOR ? len - at : LDR_SECTOR;
        memset(s_buf, 0xFF, sizeof(s_buf));
        for (uint32_t i = 0; i < n; i += FR_SECTOR) {
            if (!fr_next(&s_fs, &f, s_buf + i)) return false;
        }
        for (uint32_t i = n; i < LDR_SECTOR; ++i) s_buf[i] = 0xFFU;
        sha256_update(&s, s_buf, n);
        if (write) {
            if (at % BLOCK == 0U &&
                esp_rom_spiflash_erase_block((LDR_SLOT_OFFSET + at) / BLOCK) != ESP_ROM_SPIFLASH_RESULT_OK) return false;
            if (!flash_write(LDR_SLOT_OFFSET + at, s_buf, LDR_SECTOR)) return false;
        }
        progress(at + n, len);
    }
    sha256_final(&s, got);
    return memcmp(got, sha, 32) == 0;
}

/* Fast first, then slowly: long wires or a worn card can fail at speed. */
static bool card_has(const char *name, uint32_t len, const uint8_t sha[32]) {
    for (uint32_t div = 4U; div <= 32U; div += div == 4U ? 4U : 24U) { /* 20, 10, 2.5 MHz */
        if (sd_open(div) && fr_mount(&s_fs, sd_read) && file_pass(name, len, sha, false)) return true;
    }
    return false;
}

static bool fill_slot(const char *name, uint32_t len, const uint8_t sha[32]) {
    for (int i = 0; i < 3; ++i) {
        if (file_pass(name, len, sha, true) && slot_matches(len, sha)) return true;
        sd_open(32U);
    }
    return false;
}

/* ---- start selection, as in the bootloader ---- */
typedef struct {
    uint32_t seq;
    uint8_t  label[20];
    uint32_t state;
    uint32_t crc;
} otadata_t;

static bool ota_valid(const otadata_t *o) {
    return o->seq != 0xFFFFFFFFU && o->crc == esp_rom_crc32_le(0xFFFFFFFFU, (const uint8_t *)&o->seq, 4) &&
           o->state != 3U && o->state != 4U; /* Invalid, aborted */
}

/* The new entry goes into the sector that is not in use. */
static bool select_slot0(void) {
    otadata_t o[2];
    if (!flash_read(OTADATA, &o[0], sizeof(o[0])) || !flash_read(OTADATA + LDR_SECTOR, &o[1], sizeof(o[1]))) return false;
    const bool v0 = ota_valid(&o[0]), v1 = ota_valid(&o[1]);
    const int active = v0 && (!v1 || o[0].seq >= o[1].seq) ? 0 : 1;
    uint32_t seq = v0 || v1 ? o[active].seq + 1U : 1U;
    if ((seq - 1U) % 2U != 0U) seq++; /* Even: slot 0 */
    const int to = v0 || v1 ? active ^ 1 : 0;
    otadata_t n;
    memset(&n, 0xFF, sizeof(n));
    n.seq = seq;
    n.state = 2U; /* Valid */
    n.crc = esp_rom_crc32_le(0xFFFFFFFFU, (const uint8_t *)&n.seq, 4);
    const uint32_t at = OTADATA + (uint32_t)to * LDR_SECTOR;
    otadata_t back;
    return esp_rom_spiflash_erase_sector(at / LDR_SECTOR) == ESP_ROM_SPIFLASH_RESULT_OK &&
           flash_write(at, &n, sizeof(n)) && flash_read(at, &back, sizeof(back)) && memcmp(&n, &back, sizeof(n)) == 0;
}

static void __attribute__((noreturn)) restart(void) {
    select_slot0(); /* On failure the loader runs again */
    software_reset();
}

static bool desc_load(void) {
    bool found = false;
    ldr_desc_t d;
    for (uint32_t i = 0; i < 2U; ++i) {
        if (!flash_read(LDR_PART_OFFSET + LDR_DESC_OFFSET + i * LDR_SECTOR, &d, sizeof(d))) continue;
        if (d.magic != LDR_DESC_MAGIC || d.crc != esp_rom_crc32_le(0U, (const uint8_t *)&d, offsetof(ldr_desc_t, crc))) continue;
        if (!found || (int32_t)(d.seq - s_desc.seq) > 0) s_desc = d;
        found = true;
    }
    return found;
}

static bool boot_button(void) { return (REG_READ(GPIO_IN_REG) & (1U << RLP_BOOT_BTN_GPIO)) == 0U; }

static void go_app(void) {
    step("Loading app");
    ldr_err_t err = LDR_OK;
    /* The way back must be sure before the launcher leaves the flash. A bad copy of the app only
     * costs time: it is checked while it is written, and then the launcher comes back. */
    if (!card_has(LDR_HOME_FILE, s_desc.home_len, s_desc.home_sha)) err = LDR_ERR_HOME_FILE;
    if (err == LDR_OK) {
        s_bar = 0;
        lcd_line(120, "[", s_desc.text);
        lcd_text(LEFT + 16 + 16 * BAR_CELLS, 120, "]", s_desc.text);
        lcd_line(168, "RESET: back", s_desc.text);
        if (fill_slot(LDR_APP_FILE, s_desc.head_len, s_desc.head_sha)) {
            REG_WRITE(NOTE_REG, 0);
            restart();
        }
        err = LDR_ERR_APP_FILE;
    }
    REG_WRITE(NOTE_REG, LDR_NOTE_FAILED | (uint32_t)err); /* The launcher shows it */
}

/* Quick look at the name. Most of the time it saves a complete check of the slot. */
static bool slot_is_launcher(void) {
    esp_app_desc_t d;
    return flash_read(LDR_SLOT_OFFSET + 0x20U, &d, sizeof(d)) &&
           memcmp(d.project_name, k_desc.project_name, sizeof("overseer")) == 0;
}

static void go_home(void) {
    if (slot_is_launcher() && slot_matches(s_desc.home_len, s_desc.home_sha)) restart();
    step(lcd_tall() ? "Back to home" : "Loading launcher");
    while (!card_has(LDR_HOME_FILE, s_desc.home_len, s_desc.home_sha)) {
        lcd_line(88, "SD card needed", s_desc.accent);
        lcd_line(120, "It has OverSeer", s_desc.text);
        const bool app_ok = slot_matches(s_desc.head_len, s_desc.head_sha);
        lcd_line(168, app_ok ? "BOOT: start app" : "", s_desc.text);
        for (int i = 0; i < 200; ++i) {
            if (app_ok && boot_button()) {
                REG_WRITE(NOTE_REG, 0);
                while (boot_button()) {} /* Held at reset, this pin starts the USB download mode */
                esp_rom_delay_us(50000);
                restart();
            }
            esp_rom_delay_us(10000);
        }
        step(lcd_tall() ? "Back to home" : "Loading launcher");
    }
    lcd_line(168, "", s_desc.text);
    step(lcd_tall() ? "Back to home" : "Loading launcher");
    fill_slot(LDR_HOME_FILE, s_desc.home_len, s_desc.home_sha);
    if (!slot_matches(s_desc.home_len, s_desc.home_sha)) software_reset(); /* Try again from the start */
    restart();
}

void loader_main(void) {
    Cache_Read_Disable_rom(0);
    REG_WRITE(RTC_CNTL_WDTWPROTECT_REG, WDT_KEY);
    REG_WRITE(RTC_CNTL_WDTCONFIG0_REG, 0);
    REG_WRITE(TIMG_WDTWPROTECT_REG(0), WDT_KEY);
    REG_WRITE(TIMG_WDTCONFIG0_REG(0), 0);

    /* 160 MHz instead of 80. The clock of the peripherals and the voltage stay as they are. */
    volatile uint32_t *clk = (volatile uint32_t *)DPORT_CPU_PER_CONF_REG;
    *clk = (*clk & ~(uint32_t)DPORT_CPUPERIOD_SEL_M) | (1U << DPORT_CPUPERIOD_SEL_S);
    ets_update_cpu_frequency_rom(160);

    extern uint8_t _bss_start[], _bss_end[];
    memset(_bss_start, 0, (size_t)(_bss_end - _bss_start));

    const bool to_app = REG_READ(NOTE_REG) == LDR_NOTE_GO_APP;
    if (to_app) REG_WRITE(NOTE_REG, 0);
    else if (esp_rom_get_reset_reason(0) == RESET_REASON_CHIP_POWER_ON) REG_WRITE(NOTE_REG, LDR_NOTE_COLD);
    if (!desc_load()) restart(); /* Nothing to swap: the slot is the best guess */
    esp_rom_gpio_pad_select_gpio(RLP_BOOT_BTN_GPIO);
    PIN_INPUT_ENABLE(IO_MUX_GPIO0_REG);
    gpio_pad_pullup(RLP_BOOT_BTN_GPIO);
    lcd_open();
    esp_rom_printf("loader: to %s\n", to_app ? "app" : "launcher");
    if (to_app) go_app();
    go_home();
}
