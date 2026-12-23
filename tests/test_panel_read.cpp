/* Reads pixels from a simulated ILI9341, clock by clock. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PANEL_TEST 1
static struct {
    uint16_t px[24];
    bool sck, mosi, cs, dc, out;
    int bits;
    uint8_t cmd;
    long pos;
    int errors;
} P;

static void pin(int p, bool v) {
    if (p == 14 && v != P.sck) {
        P.sck = v;
        if (P.cs) return;
        if (v && !P.dc) {
            P.cmd = (uint8_t)(P.cmd << 1 | (P.mosi ? 1 : 0));
            if (++P.bits == 8) P.pos = -9; /* Eight clocks without meaning come first */
        } else if (!v && P.dc) {
            if (P.cmd != 0x2E || P.bits != 8) P.errors++;
            if (++P.pos >= 0) {
                const long i = P.pos / 24;
                if (i >= 24) { if (P.pos > 24 * 24) P.errors++; return; }
                const uint32_t c = P.px[i];
                const uint32_t rgb = (c >> 11) << 19 | (c >> 5 & 63U) << 10 | (c & 31U) << 3;
                P.out = rgb >> (23 - P.pos % 24) & 1U;
            } else {
                P.out = true;
            }
        }
    } else if (p == 13) P.mosi = v;
    else if (p == 15) P.cs = v;
    else if (p == 2) P.dc = v;
}
#define PIN_HIGH(p) pin(p, true)
#define PIN_LOW(p)  pin(p, false)
#define PIN_IN(p)   (P.out ? 1U : 0U)
struct panel_pins_t { int taken; };
static void panel_take(panel_pins_t *s) { s->taken = 1; PIN_LOW(14); PIN_HIGH(15); }
static void panel_give_back(const panel_pins_t *s) { if (!s->taken || !P.cs || P.sck) P.errors++; }

#include "../link/OverSeerLink/src/panel_read.h"

int main(void) {
    static const uint16_t kSome[8] = { 0x0000, 0xFFFF, 0xF800, 0x07E0, 0x001F, 0x8410, 0x1234, 0xA5C3 };
    uint8_t got[48];
    P.cs = true;
    for (int i = 0; i < 24; ++i) P.px[i] = (uint16_t)(kSome[i % 8] ^ (i / 8) * 0x0821);
    panel_read((uint16_t *)(void *)got, 24);
    for (int i = 0; i < 24; ++i) {
        if ((got[i * 2] << 8 | got[i * 2 + 1]) != P.px[i]) P.errors++;
    }
    printf("%s panel read\n", P.errors ? "FAIL" : "PASS");
    return P.errors ? 1 : 0;
}
