/* The boards and the rules to tell them apart. No ESP-IDF includes, so this is tested on the PC.
 * Pins of all boards but the ESP32-2432S024R: board files of github.com/bmorcelli/Launcher. */
#include "board.h"

#include <string.h>

#define ILI_TURN { 0x48, 0x28, 0x88, 0xE8 }
#define ST_TURN  { 0x00, 0x60, 0xC0, 0xA0 }

/* What the ESP32 boards of the "Cheap Yellow Display" family share. The pins for capacitive touch are
 * free or harmless on the boards that have another touch chip. */
#define CYD .sda = 33, .scl = 32, .rst = 25, .irq = 21, \
    .miso = 12, .mosi = 13, .sclk = 14, .cs = 15, .dc = 2, \
    .sd_sck = 18, .sd_miso = 19, .sd_mosi = 23, .sd_cs = 5, .high = { -1, -1, -1, -1 }

/* The place in this list is stored in the settings: only add at the end. */
const rlp_board_t k_boards[] = {
#if RLP_HEADLESS
    /* The pins of the SD card come from the settings (headless/no_screen.c) */
    { .id = RLP_HW_COMPAT_ID, .catalog = "", .light = { -1, -1 }, .sda = -1, .scl = -1, .rst = -1, .irq = -1,
      .miso = -1, .mosi = -1, .sclk = -1, .cs = -1, .dc = -1,
      .sd_sck = -1, .sd_miso = -1, .sd_mosi = -1, .sd_cs = -1, .high = { -1, -1, -1, -1 } },
#elif !RLP_IS_S3
    { .id = "ESP32-2432S024R", .catalog = "CYD", .words = { "S024R", "S024_GUITION", "W328R" }, .tuned = true,
      .w = 320, .h = 240, .panel = RLP_PANEL_ILI9341, .madctl = ILI_TURN, .touch = RLP_TOUCH_XPT_SHARED,
      .light = { 27, -1 }, CYD },
    { .id = "ESP32-2432S028R", .catalog = "CYD", .words = { "S028", "1USB" },
      .w = 320, .h = 240, .panel = RLP_PANEL_ILI9341, .madctl = ILI_TURN, .touch = RLP_TOUCH_XPT_OWN,
      .light = { 21, -1 }, CYD },
    /* The version with two USB sockets has another panel that shows inverted colours. */
    { .id = "ESP32-2432S028R-2USB", .catalog = "CYD", .words = { "2USB", "2-USB" }, .invert = true,
      .w = 320, .h = 240, .panel = RLP_PANEL_ILI9341, .madctl = ILI_TURN, .touch = RLP_TOUCH_XPT_OWN,
      .light = { 21, -1 }, CYD },
    { .id = "ESP32-2432W328C", .catalog = "CYD-2432W328C", /* Also 2432S024C */
      .w = 320, .h = 240, .panel = RLP_PANEL_ILI9341, .madctl = ILI_TURN, .touch = RLP_TOUCH_CST8XX,
      .light = { 27, -1 }, CYD },
    { .id = "ESP32-2432S032R", .catalog = "CYD-2432S032R",
      .w = 320, .h = 240, .panel = RLP_PANEL_ST7789, .madctl = ST_TURN, .touch = RLP_TOUCH_XPT_SHARED,
      .light = { 27, -1 }, CYD },
    { .id = "ESP32-2432S032C", .catalog = "CYD-2432S032C",
      .w = 320, .h = 240, .panel = RLP_PANEL_ST7789, .madctl = ST_TURN, .touch = RLP_TOUCH_GT911,
      .light = { 27, -1 }, CYD },
    { .id = "ESP32-3248S035R", .catalog = "CYD-3248S035R",
      .w = 480, .h = 320, .panel = RLP_PANEL_ST7796, .madctl = ILI_TURN, .touch = RLP_TOUCH_XPT_SHARED,
      .light = { 27, -1 }, CYD },
    { .id = "ESP32-3248S035C", .catalog = "CYD-3248S035C",
      .w = 480, .h = 320, .panel = RLP_PANEL_ST7796, .madctl = ILI_TURN, .touch = RLP_TOUCH_GT911,
      .light = { 27, -1 }, CYD },
#else
    /* LCDWIKI, 2.8 inch. The card slot has four data wires. SPI needs only these. */
    { .id = "ES3C28P", .catalog = "es3c28p", .invert = true,
      .w = 320, .h = 240, .panel = RLP_PANEL_ILI9341, .madctl = ILI_TURN, .touch = RLP_TOUCH_FT6X36,
      .light = { 45, -1 }, .sda = 16, .scl = 15, .rst = 18, .irq = 17,
      .miso = 13, .mosi = 11, .sclk = 12, .cs = 10, .dc = 46,
      .sd_sck = 38, .sd_miso = 39, .sd_mosi = 40, .sd_cs = 47,
      .high = { 1, -1, -1, -1 } }, /* Loudspeaker off */
    /* LilyGO T-Deck and T-Deck Plus. The radio is not used. */
    { .id = "T-DECK", .catalog = "t-deck", .invert = true, .keys = true, .sd_on_lcd = true,
      .w = 320, .h = 240, .panel = RLP_PANEL_ST7789, .madctl = ST_TURN, .touch = RLP_TOUCH_GT911,
      .light = { 42, -1 }, .sda = 18, .scl = 8, .rst = -1, .irq = 16,
      .miso = 38, .mosi = 41, .sclk = 40, .cs = 12, .dc = 11,
      .sd_sck = 40, .sd_miso = 38, .sd_mosi = 41, .sd_cs = 39,
      /* Power for the parts on the board, then the select pins of radio, display and card */
      .high = { 10, 9, 12, 39 } },
#endif
};
const size_t k_board_count = sizeof(k_boards) / sizeof(k_boards[0]);

/* In RAM: the interrupt of the display reads it. */
rlp_board_t g_board;
static size_t s_index = 0;

static bool holds(const uint8_t raw[5], uint32_t want, unsigned bits) {
    uint64_t v = 0;
    for (int i = 0; i < 5; ++i) v = (v << 8) | raw[i];
    for (unsigned at = 0; at + bits <= 40U; ++at) {
        if (((v >> at) & ((1ULL << bits) - 1U)) == want) return true;
    }
    return false;
}

rlp_panel_t rlp_board_panel_of(const uint8_t d3[5], const uint8_t id[5]) {
    if (holds(d3, 0x009341U, 24U)) return RLP_PANEL_ILI9341;
    if (holds(d3, 0x007796U, 24U)) return RLP_PANEL_ST7796;
    if (holds(id, 0x858552U, 24U)) return RLP_PANEL_ST7789;
    return RLP_PANEL_UNKNOWN;
}

/* 16 bits after the command: one low bit, 12 bits of the value, three low bits */
#define XPT_FRAME(v) (((v) & 0x8007U) == 0U)
#define XPT_VALUE(v) ((int)((v) >> 3))

bool rlp_board_xpt_answers(const uint16_t *low, const uint16_t *high, size_t n) {
    /* Without a chip the line follows the pull: all zeros, then all ones. */
    for (size_t i = 0; i < n; ++i) {
        if (!XPT_FRAME(low[i]) || !XPT_FRAME(high[i]) || low[i] == 0U) return false;
    }
    return n > 0U;
}

bool rlp_board_xpt_plausible(const uint16_t *t0, const uint16_t *t1, size_t n) {
    int lo = 4096, hi = 0;
    for (size_t i = 0; i < n; ++i) {
        if (!XPT_FRAME(t0[i]) || !XPT_FRAME(t1[i])) return false;
        const int a = XPT_VALUE(t0[i]), d = XPT_VALUE(t1[i]) - a;
        /* The two voltages of a diode, about 0.6 and 0.7 V */
        if (a < 300 || a > 1600 || d < 40 || d > 400) return false;
        if (a < lo) lo = a;
        if (a > hi) hi = a;
    }
    return n > 0U && hi - lo < 100;
}

void rlp_board_use(size_t index, rlp_touch_t touch) {
    if (index >= k_board_count) index = 0;
    s_index = index;
    g_board = k_boards[index];
    g_board.touch = (uint8_t)touch;
#if !RLP_IS_S3 && !RLP_HEADLESS
    /* The light is on 21 where the touch chip has its own pins. Without touch nothing tells. On boards
     * with capacitive touch 21 belongs to the touch chip. */
    if (touch == RLP_TOUCH_NONE) {
        g_board.light[0] = 27;
        g_board.light[1] = 21;
    } else {
        g_board.light[0] = touch == RLP_TOUCH_XPT_OWN ? 21 : 27;
        g_board.light[1] = -1;
    }
#endif
}

#if !RLP_IS_S3 && !RLP_HEADLESS
static size_t row(const char *id) {
    for (size_t i = 0; i < k_board_count; ++i) if (strcmp(k_boards[i].id, id) == 0) return i;
    return 0;
}
#endif

void rlp_board_pick(rlp_panel_t panel, rlp_touch_t touch) {
#if RLP_HEADLESS
    (void)panel;
    rlp_board_use(0, touch);
#elif RLP_IS_S3
    /* The two boards have different touch chips. board_find.c passes the panel of the board it found. */
    rlp_board_use(panel == RLP_PANEL_ST7789 ? 1U : 0U, touch);
#else
    const char *id = "ESP32-2432S024R";
    if (panel == RLP_PANEL_ST7796) id = touch == RLP_TOUCH_GT911 ? "ESP32-3248S035C" : "ESP32-3248S035R";
    else if (touch == RLP_TOUCH_XPT_OWN) id = panel == RLP_PANEL_ST7789 ? "ESP32-2432S028R-2USB" : "ESP32-2432S028R";
    else if (touch == RLP_TOUCH_GT911) id = "ESP32-2432S032C";
    else if (panel == RLP_PANEL_ST7789) id = "ESP32-2432S032R";
    else if (touch == RLP_TOUCH_CST8XX) id = "ESP32-2432W328C";
    rlp_board_use(row(id), touch);
#endif
}

uint32_t rlp_board_pack(void) { return (uint32_t)(s_index + 1U) | ((uint32_t)g_board.touch + 1U) << 8; }

bool rlp_board_unpack(uint32_t v, size_t *index, rlp_touch_t *touch) {
    const uint32_t i = v & 0xFFU, t = v >> 8;
    if (i == 0U || i > k_board_count || t == 0U || t > (uint32_t)RLP_TOUCH_COUNT) return false;
    *index = i - 1U;
    *touch = (rlp_touch_t)(t - 1U);
    return true;
}
