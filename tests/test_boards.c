/* Usage: built once as it is (ESP32) and once with -DCONFIG_IDF_TARGET_ESP32S3=1 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "board.h"

static const char *pick(rlp_panel_t p, rlp_touch_t t) {
    rlp_board_pick(p, t);
    assert(g_board.touch == t);
    return g_board.id;
}

static void shifted(uint32_t v, unsigned at, uint8_t out[5]) {
    const uint64_t w = (uint64_t)v << at;
    for (int i = 0; i < 5; ++i) out[i] = (uint8_t)(w >> (32 - 8 * i));
}

int main(void) {
    const uint8_t none[5] = { 0 }, ones[5] = { 255, 255, 255, 255, 255 };
    uint8_t r[5];
    for (unsigned at = 0; at <= 16U; ++at) { /* Panels start with a byte or a bit without meaning */
        shifted(0x009341, at, r);
        assert(rlp_board_panel_of(r, none) == RLP_PANEL_ILI9341);
        shifted(0x007796, at, r);
        assert(rlp_board_panel_of(r, ones) == RLP_PANEL_ST7796);
        shifted(0x858552, at, r);
        assert(rlp_board_panel_of(none, r) == RLP_PANEL_ST7789);
    }
    assert(rlp_board_panel_of(none, none) == RLP_PANEL_UNKNOWN);
    assert(rlp_board_panel_of(ones, ones) == RLP_PANEL_UNKNOWN);

    const uint16_t zero[3] = { 0 }, high[3] = { 0xFFFF, 0xFFFF, 0xFFFF };
    const uint16_t t0[3] = { 745 << 3, 750 << 3, 741 << 3 }, t1[3] = { 890 << 3, 893 << 3, 889 << 3 };
    const uint16_t wild[3] = { 745 << 3, 1200 << 3, 400 << 3 }, bits[3] = { 0x1751, 0x1748, 0x1748 };
    assert(rlp_board_xpt_answers(t0, t0, 3));
    assert(!rlp_board_xpt_answers(zero, high, 3)); /* No chip: the line follows the pull */
    assert(!rlp_board_xpt_answers(zero, zero, 3)); /* Tied to ground */
    assert(!rlp_board_xpt_answers(high, high, 3));
    assert(!rlp_board_xpt_answers(t0, bits, 3) && !rlp_board_xpt_answers(t0, t0, 0));
    assert(rlp_board_xpt_plausible(t0, t1, 3));
    assert(!rlp_board_xpt_plausible(t0, t0, 3) && !rlp_board_xpt_plausible(zero, zero, 3));
    assert(!rlp_board_xpt_plausible(high, high, 3) && !rlp_board_xpt_plausible(wild, t1, 3));

    size_t index;
    rlp_touch_t touch;
    for (size_t i = 0; i < k_board_count; ++i) {
        const rlp_board_t *b = &k_boards[i];
        assert(b->w <= RLP_LCD_MAX_WIDTH && b->h < b->w && b->panel != RLP_PANEL_UNKNOWN && b->touch != RLP_TOUCH_NONE);
        for (size_t k = 0; k < i; ++k) assert(strcmp(b->id, k_boards[k].id) != 0);
        /* What is written down comes back, also for a board of this kind without touch */
        for (int t = 0; t < RLP_TOUCH_COUNT; ++t) {
            rlp_board_use(i, (rlp_touch_t)t);
            assert(rlp_board_unpack(rlp_board_pack(), &index, &touch) && index == i && (int)touch == t);
        }
        /* The light is where the list says it is */
        rlp_board_use(i, (rlp_touch_t)b->touch);
        assert(memcmp(&g_board, b, sizeof(*b)) == 0);
    }
    assert(!rlp_board_unpack(0, &index, &touch) && !rlp_board_unpack(0xFFFF, &index, &touch));
    assert(!rlp_board_unpack(0x0100U | (k_board_count + 1U), &index, &touch) && !rlp_board_unpack(1, &index, &touch));

#if RLP_IS_S3
    assert(!strcmp(pick(RLP_PANEL_ILI9341, RLP_TOUCH_FT6X36), "ES3C28P"));
    assert(!strcmp(pick(RLP_PANEL_ST7789, RLP_TOUCH_GT911), "T-DECK") && g_board.keys);
    assert(!strcmp(pick(RLP_PANEL_ST7789, RLP_TOUCH_NONE), "T-DECK"));
#else
    assert(!strcmp(k_boards[0].id, RLP_HW_COMPAT_ID)); /* rlp_board_settle() relies on it */
    assert(!strcmp(pick(RLP_PANEL_ILI9341, RLP_TOUCH_XPT_SHARED), "ESP32-2432S024R") && RLP_BOARD_TUNED);
    assert(!strcmp(pick(RLP_PANEL_UNKNOWN, RLP_TOUCH_XPT_SHARED), "ESP32-2432S024R"));
    assert(!strcmp(pick(RLP_PANEL_ILI9341, RLP_TOUCH_XPT_OWN), "ESP32-2432S028R") && !RLP_BOARD_TUNED);
    assert(g_board.light[0] == 21 && g_board.light[1] == -1);
    assert(!strcmp(pick(RLP_PANEL_ST7789, RLP_TOUCH_XPT_OWN), "ESP32-2432S028R-2USB") && g_board.invert);
    assert(!strcmp(pick(RLP_PANEL_ILI9341, RLP_TOUCH_CST8XX), "ESP32-2432W328C"));
    assert(!strcmp(pick(RLP_PANEL_ST7789, RLP_TOUCH_XPT_SHARED), "ESP32-2432S032R"));
    assert(!strcmp(pick(RLP_PANEL_ST7789, RLP_TOUCH_GT911), "ESP32-2432S032C"));
    assert(!strcmp(pick(RLP_PANEL_ST7796, RLP_TOUCH_XPT_SHARED), "ESP32-3248S035R") && g_board.w == 480);
    assert(!strcmp(pick(RLP_PANEL_ST7796, RLP_TOUCH_GT911), "ESP32-3248S035C"));
    /* Nothing tells where the light is */
    pick(RLP_PANEL_ILI9341, RLP_TOUCH_NONE);
    assert(g_board.light[0] == 27 && g_board.light[1] == 21);
#endif
    printf("test_boards: OK (%u)\n", (unsigned)k_board_count);
    return 0;
}
