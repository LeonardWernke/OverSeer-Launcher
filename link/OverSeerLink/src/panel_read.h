#pragma once
/*
 * Reads pixels back from an ILI9341 on SPI by moving the pins directly. For display libraries that
 * cannot read. The caller has set the window. The SPI unit must be idle; afterwards the pins belong
 * to it again.
 */
#include <stdint.h>

#ifndef LINK_PIN_SCLK
#define LINK_PIN_SCLK 14
#define LINK_PIN_MOSI 13
#define LINK_PIN_MISO 12
#define LINK_PIN_CS   15
#define LINK_PIN_DC   2
#endif

#ifndef PANEL_TEST
#include <soc/gpio_periph.h>
#include <soc/gpio_reg.h>
#include <soc/gpio_sig_map.h>
#include <soc/io_mux_reg.h>
static_assert(LINK_PIN_SCLK < 32 && LINK_PIN_MOSI < 32 && LINK_PIN_MISO < 32 && LINK_PIN_CS < 32 && LINK_PIN_DC < 32,
              "Only pins 0 to 31");
#define PIN_HIGH(p) REG_WRITE(GPIO_OUT_W1TS_REG, 1UL << (p))
#define PIN_LOW(p)  REG_WRITE(GPIO_OUT_W1TC_REG, 1UL << (p))
#define PIN_IN(p)   ((REG_READ(GPIO_IN_REG) >> (p)) & 1U)

struct panel_pins_t { uint32_t mux[4], sel[4], out, en, miso; };
static const uint8_t kPanelPins[4] = { LINK_PIN_SCLK, LINK_PIN_MOSI, LINK_PIN_CS, LINK_PIN_DC };

static void panel_take(panel_pins_t *s) {
    s->out = REG_READ(GPIO_OUT_REG);
    s->en = REG_READ(GPIO_ENABLE_REG);
    s->miso = REG_READ(GPIO_PIN_MUX_REG[LINK_PIN_MISO]);
    REG_SET_BIT(GPIO_PIN_MUX_REG[LINK_PIN_MISO], FUN_IE);
    PIN_LOW(LINK_PIN_SCLK);
    PIN_HIGH(LINK_PIN_CS);
    for (int i = 0; i < 4; ++i) {
        const uint8_t p = kPanelPins[i];
        s->mux[i] = REG_READ(GPIO_PIN_MUX_REG[p]);
        s->sel[i] = REG_READ(GPIO_FUNC0_OUT_SEL_CFG_REG + 4U * p);
        REG_WRITE(GPIO_ENABLE_W1TS_REG, 1UL << p);
        REG_WRITE(GPIO_FUNC0_OUT_SEL_CFG_REG + 4U * p, SIG_GPIO_OUT_IDX);
        PIN_FUNC_SELECT(GPIO_PIN_MUX_REG[p], PIN_FUNC_GPIO);
    }
}

static void panel_give_back(const panel_pins_t *s) {
    for (int i = 0; i < 4; ++i) {
        const uint8_t p = kPanelPins[i];
        if (s->out & (1UL << p)) PIN_HIGH(p); else PIN_LOW(p);
        REG_WRITE(GPIO_FUNC0_OUT_SEL_CFG_REG + 4U * p, s->sel[i]);
        REG_WRITE(GPIO_PIN_MUX_REG[p], s->mux[i]);
        if (!(s->en & (1UL << p))) REG_WRITE(GPIO_ENABLE_W1TC_REG, 1UL << p);
    }
    REG_WRITE(GPIO_PIN_MUX_REG[LINK_PIN_MISO], s->miso);
}
#endif

/* The display changes its bit after the clock falls. The repeated write gives it time (60 ns or more). */
static inline uint32_t panel_bits(int n) {
    uint32_t v = 0;
    while (n--) {
        PIN_LOW(LINK_PIN_SCLK);
        PIN_LOW(LINK_PIN_SCLK);
        v = (v << 1) | PIN_IN(LINK_PIN_MISO);
        PIN_HIGH(LINK_PIN_SCLK);
    }
    return v;
}

static void panel_read(uint16_t *px, uint32_t n) {
    panel_pins_t pins;
    panel_take(&pins);
    PIN_LOW(LINK_PIN_DC);
    PIN_LOW(LINK_PIN_CS);
    for (int b = 7; b >= 0; --b) { /* 0x2E: read memory from the start of the window */
        PIN_LOW(LINK_PIN_SCLK);
        if ((0x2E >> b) & 1) PIN_HIGH(LINK_PIN_MOSI); else PIN_LOW(LINK_PIN_MOSI);
        PIN_LOW(LINK_PIN_SCLK);
        PIN_HIGH(LINK_PIN_SCLK);
        PIN_HIGH(LINK_PIN_SCLK);
    }
    PIN_HIGH(LINK_PIN_DC);
    (void)panel_bits(8); /* One byte without meaning */
    uint8_t *o = (uint8_t *)px;
    while (n--) { /* Three bytes for each pixel: red, green, blue, the upper 6 bits count */
        const uint32_t c = panel_bits(24);
        const uint16_t v = (uint16_t)(((c >> 8) & 0xF800U) | ((c >> 5) & 0x07E0U) | ((c >> 3) & 0x001FU));
        *o++ = (uint8_t)(v >> 8);
        *o++ = (uint8_t)v;
    }
    PIN_LOW(LINK_PIN_SCLK);
    PIN_HIGH(LINK_PIN_CS);
    panel_give_back(&pins);
}
