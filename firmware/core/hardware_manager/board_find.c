#include "hardware_manager/board_find.h"

#include <stdio.h>
#include <string.h>
#include "app_manager/app_prefs.h"
#include "board.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"

#define BOARD_FORGET 0xFFFFU /* RLP_PREF_BOARD: look again, and ask if in doubt */

static rlp_panel_t s_panel = RLP_PANEL_UNKNOWN;
static rlp_touch_t s_touch = RLP_TOUCH_NONE;

static void out(int pin, int level) {
    gpio_set_level(pin, level);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
}

static void in(int pin, gpio_pull_mode_t pull) {
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    if (GPIO_IS_VALID_OUTPUT_GPIO(pin)) gpio_set_pull_mode(pin, pull); /* Pins that are only inputs have no pulls */
}

/* Leaves the bus free: the driver of the chip opens its own. Returns the first address that answers. */
static uint8_t i2c_first(int sda, int scl, const uint8_t *addr, size_t n) {
    const i2c_master_bus_config_t cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = sda,
        .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus = NULL;
    if (i2c_new_master_bus(&cfg, &bus) != ESP_OK) return 0;
    uint8_t found = 0;
    for (size_t i = 0; i < n && found == 0U; ++i) {
        if (i2c_master_probe(bus, addr[i], 20) == ESP_OK) found = addr[i];
    }
    i2c_del_master_bus(bus);
    in(sda, GPIO_FLOATING);
    in(scl, GPIO_FLOATING);
    return found;
}

#if !RLP_IS_S3
typedef struct { int clk, mosi, miso; } wires_t;
static const wires_t kShared = { 14, 13, 12 };
static const wires_t kOwn = { RLP_TOUCH_PIN_SCLK, RLP_TOUCH_PIN_MOSI, RLP_TOUCH_PIN_MISO };

/* SPI by hand, about 200 kHz: the controllers are not set up yet, and this works on any pins. */
static uint8_t shift(const wires_t *w, uint8_t tx) {
    uint8_t rx = 0;
    for (int bit = 7; bit >= 0; --bit) {
        gpio_set_level(w->mosi, (tx >> bit) & 1);
        esp_rom_delay_us(2);
        gpio_set_level(w->clk, 1);
        rx = (uint8_t)((rx << 1) | gpio_get_level(w->miso));
        esp_rom_delay_us(2);
        gpio_set_level(w->clk, 0);
    }
    return rx;
}

static uint16_t xpt_ask(const wires_t *w, uint8_t cmd) {
    gpio_set_level(RLP_TOUCH_PIN_CS, 0);
    shift(w, cmd);
    const uint8_t hi = shift(w, 0);
    const uint8_t lo = shift(w, 0);
    gpio_set_level(RLP_TOUCH_PIN_CS, 1);
    return (uint16_t)((hi << 8) | lo);
}

/* The temperature inputs give a value without a finger on the glass. */
#define XPT_TEMP0 0x85
#define XPT_TEMP1 0xF5
#define ROUNDS    6

static bool xpt_on(const wires_t *w, bool can_pull) {
    uint16_t a[ROUNDS], b[ROUNDS];
    out(RLP_TOUCH_PIN_CS, 1);
    out(w->clk, 0);
    out(w->mosi, 0);
    in(w->miso, can_pull ? GPIO_PULLDOWN_ONLY : GPIO_FLOATING);
    xpt_ask(w, XPT_TEMP0); /* The first one wakes the chip */
    if (can_pull) {
        for (int i = 0; i < ROUNDS; ++i) a[i] = xpt_ask(w, XPT_TEMP0);
        in(w->miso, GPIO_PULLUP_ONLY);
        for (int i = 0; i < ROUNDS; ++i) b[i] = xpt_ask(w, XPT_TEMP0);
    } else {
        for (int i = 0; i < ROUNDS; ++i) {
            a[i] = xpt_ask(w, XPT_TEMP0);
            b[i] = xpt_ask(w, XPT_TEMP1);
        }
    }
    xpt_ask(w, 0x80); /* Sleep */
    in(w->miso, GPIO_FLOATING); /* 12 must be low at a reset, so no pull stays on */
    const bool ok = can_pull ? rlp_board_xpt_answers(a, b, ROUNDS) : rlp_board_xpt_plausible(a, b, ROUNDS);
    in(w->clk, GPIO_FLOATING);
    in(w->mosi, GPIO_FLOATING);
    if (!ok) in(RLP_TOUCH_PIN_CS, GPIO_FLOATING);
    return ok;
}

static void panel_ask(uint8_t cmd, uint8_t rx[5]) {
    gpio_set_level(g_board.dc, 0);
    gpio_set_level(g_board.cs, 0);
    shift(&kShared, cmd);
    gpio_set_level(g_board.dc, 1);
    for (int i = 0; i < 5; ++i) rx[i] = shift(&kShared, 0);
    gpio_set_level(g_board.cs, 1);
}

static rlp_panel_t find_panel(void) {
    uint8_t d3[5], id[5];
    out(g_board.cs, 1);
    out(g_board.dc, 1);
    out(kShared.clk, 0);
    out(kShared.mosi, 0);
    in(kShared.miso, GPIO_FLOATING);
    rlp_panel_t p = RLP_PANEL_UNKNOWN;
    for (int i = 0; i < 3 && p == RLP_PANEL_UNKNOWN; ++i) {
        panel_ask(0xD3, d3);
        panel_ask(0x04, id);
        p = rlp_board_panel_of(d3, id);
    }
    rlp_log_event(RLP_LOG_INFO, "board", "Panel says D3=%02X%02X%02X%02X%02X 04=%02X%02X%02X%02X%02X",
                  d3[0], d3[1], d3[2], d3[3], d3[4], id[0], id[1], id[2], id[3], id[4]);
    return p;
}

static rlp_touch_t find_touch(void) {
    /* The display must not answer in place of the touch chip */
    out(g_board.cs, 1);
    if (xpt_on(&kShared, true)) return RLP_TOUCH_XPT_SHARED;

    /* INT low during the reset gives the GT911 its first address. The reset also wakes a CST8xx. */
    static const uint8_t kAddr[] = { 0x5D, 0x14, 0x15 };
    out(g_board.irq, 0);
    out(g_board.rst, 0);
    vTaskDelay(pdMS_TO_TICKS(12));
    gpio_set_level(g_board.rst, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    in(g_board.irq, GPIO_FLOATING);
    vTaskDelay(pdMS_TO_TICKS(80));
    const uint8_t at = i2c_first(g_board.sda, g_board.scl, kAddr, sizeof(kAddr));
    if (at != 0U) return at == 0x15 ? RLP_TOUCH_CST8XX : RLP_TOUCH_GT911;
    in(g_board.rst, GPIO_FLOATING);

    return xpt_on(&kOwn, false) ? RLP_TOUCH_XPT_OWN : RLP_TOUCH_NONE;
}

void rlp_board_probe(void) {
    rlp_board_pick(RLP_PANEL_UNKNOWN, RLP_TOUCH_NONE); /* The display pins are the same on all */
    s_touch = find_touch();
    s_panel = find_panel();
    rlp_board_pick(s_panel, s_touch);
}
#else
void rlp_board_probe(void) {
    static const uint8_t kFt[] = { 0x38 }, kDeck[] = { 0x5D, 0x14, 0x55 }; /* The last one is the keyboard */
    const rlp_board_t *es = &k_boards[0], *deck = &k_boards[1];
    /* On the T-Deck this pin is a data line with a pull-up: only pull it low, never drive it high. */
    in(es->rst, GPIO_PULLUP_ONLY);
    out(es->rst, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    in(es->rst, GPIO_PULLUP_ONLY);
    vTaskDelay(pdMS_TO_TICKS(200));
    s_panel = RLP_PANEL_ILI9341;
    if (i2c_first(es->sda, es->scl, kFt, sizeof(kFt)) != 0U) {
        s_touch = RLP_TOUCH_FT6X36;
    } else {
        for (size_t i = 0; i < sizeof(deck->high); ++i) if (deck->high[i] >= 0) out(deck->high[i], 1);
        uint8_t at = 0;
        /* The parts have just got their power. The keyboard may answer before the touch chip. */
        for (int i = 0; i < 12 && (at == 0U || (at == 0x55 && i < 4)); ++i) {
            vTaskDelay(pdMS_TO_TICKS(100));
            at = i2c_first(deck->sda, deck->scl, kDeck, sizeof(kDeck));
        }
        if (at != 0U) {
            s_panel = RLP_PANEL_ST7789;
            /* The keyboard answers with and without a touch chip */
            if (at != 0x55) s_touch = RLP_TOUCH_GT911;
        } else {
            for (size_t i = 0; i < sizeof(deck->high); ++i) if (deck->high[i] >= 0) in(deck->high[i], GPIO_FLOATING);
            s_panel = RLP_PANEL_UNKNOWN;
        }
    }
    rlp_board_pick(s_panel, s_touch);
}
#endif

const char *rlp_board_parts(void) {
    static const char *const kPanel[] = { "unknown panel", "ILI9341", "ST7789", "ST7796" };
    static const char *const kTouch[RLP_TOUCH_COUNT] = {
        "no touch", "XPT2046", "XPT2046, own pins", "CST8xx", "FT6x36", "GT911",
    };
    static char s[40];
    snprintf(s, sizeof(s), "%s, %s", kPanel[g_board.panel & 3U],
             kTouch[g_board.touch < RLP_TOUCH_COUNT ? g_board.touch : 0]);
    return s;
}

void rlp_board_keep(void) {
    const uint32_t v = rlp_board_pack();
    size_t      index = 0;
    rlp_touch_t touch;
    /* A panel that is the other way round than the list says: that is what the colour setting is for */
    if (rlp_board_unpack(v, &index, &touch) && g_board.invert != k_boards[index].invert) {
        g_board.invert = k_boards[index].invert;
        rlp_pref_set(RLP_PREF_LCD_COLORS, rlp_pref_get(RLP_PREF_LCD_COLORS) ^ 1U);
    }
    if (rlp_pref_get(RLP_PREF_BOARD) != v) rlp_pref_set(RLP_PREF_BOARD, v);
}

void rlp_board_forget(void) { rlp_pref_set(RLP_PREF_BOARD, BOARD_FORGET); }

void rlp_board_try(unsigned n) {
#if RLP_IS_S3
    (void)n; /* The two boards have their displays on other pins, so there is nothing to try */
#else
    static const struct { rlp_panel_t panel; bool invert; } kTry[RLP_BOARD_TRIES] = {
        { RLP_PANEL_ILI9341, false }, { RLP_PANEL_ST7789, false }, { RLP_PANEL_ST7796, false }, { RLP_PANEL_ILI9341, true },
    };
    rlp_board_pick(kTry[n % RLP_BOARD_TRIES].panel, s_touch);
    /* The 2.8 inch board with two USB sockets has a line of its own, the others do not */
    if (kTry[n % RLP_BOARD_TRIES].invert) g_board.invert = true;
#endif
}

bool rlp_board_settle(void) {
    const uint32_t pref = rlp_pref_get(RLP_PREF_BOARD);
    size_t      index = 0;
    rlp_touch_t touch = RLP_TOUCH_NONE;
    bool last = rlp_board_unpack(pref, &index, &touch);
#if !RLP_IS_S3
    /* An update from the time when each board had its own firmware: only this one was ever released. */
    if (pref == 0U && rlp_pref_get(RLP_PREF_STARTED) != 0U) {
        index = 0;
        touch = RLP_TOUCH_XPT_SHARED;
        last = true;
    }
#endif
    bool ask = false;
    if (s_touch == RLP_TOUCH_NONE && last && touch != RLP_TOUCH_NONE) {
        rlp_log_event(RLP_LOG_WARN, "board", "The touch chip did not answer: taking the last one");
        s_touch = touch;
    }
    if (s_panel != RLP_PANEL_UNKNOWN) rlp_board_pick(s_panel, s_touch);
    else if (last) rlp_board_use(index, s_touch);
    else {
        rlp_board_pick(s_panel, s_touch);
        ask = true;
    }
#if RLP_IS_S3
    if (ask) {
        rlp_log_event(RLP_LOG_WARN, "board", "No known part answers: taken for %s", g_board.id);
        return false;
    }
#endif
    if (!ask) rlp_board_keep();
    rlp_log_event(RLP_LOG_INFO, "board", "%s (%s)%s", g_board.id, rlp_board_parts(), ask ? ", not certain" : "");
    return ask;
}
