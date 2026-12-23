/* Apps with TFT_eSPI: the library itself can read the display. */
#if __has_include(<TFT_eSPI.h>)
#include "link_screen.h"
#include "OverSeerLink.h"
#include <TFT_eSPI.h>

static TFT_eSPI *s_tft;

/* Runs f without the viewport of the app and puts it back. */
template <class F> static void whole_screen(F f) {
    const int x = s_tft->getViewportX(), y = s_tft->getViewportY();
    const int w = s_tft->getViewportWidth(), h = s_tft->getViewportHeight();
    const bool d = s_tft->getViewportDatum();
    const bool on = x || y || w != s_tft->width() || h != s_tft->height();
    if (on) s_tft->resetViewport();
    f();
    if (on) s_tft->setViewport(x, y, w, h, d);
}

static int  t_w(void) { int v = 0; whole_screen([&] { v = s_tft->width(); }); return v; }
static int  t_h(void) { int v = 0; whole_screen([&] { v = s_tft->height(); }); return v; }
static void t_read(int x, int y, int w, int h, uint16_t *p) { whole_screen([&] { s_tft->readRect(x, y, w, h, p); }); }
static void t_write(int x, int y, int w, int h, uint16_t *p) { whole_screen([&] { s_tft->pushRect(x, y, w, h, p); }); }
static void t_fill(int x, int y, int w, int h, uint16_t c) { whole_screen([&] { s_tft->fillRect(x, y, w, h, c); }); }

static void found(TFT_eSPI *t) {
    static const link_screen_t kScreen = { t_w, t_h, t_read, t_write, t_fill };
    s_tft = t;
    overseerLinkScreen(&kScreen);
}

extern "C" {
void __real__ZN8TFT_eSPI4initEh(TFT_eSPI *t, uint8_t c) __attribute__((weak));
void __real__ZN8TFT_eSPI5beginEh(TFT_eSPI *t, uint8_t c) __attribute__((weak));
uint8_t __real__ZN8TFT_eSPI8getTouchEPtS0_t(TFT_eSPI *t, uint16_t *x, uint16_t *y, uint16_t z) __attribute__((weak));

void __wrap__ZN8TFT_eSPI4initEh(TFT_eSPI *t, uint8_t c) {
    __real__ZN8TFT_eSPI4initEh(t, c);
    found(t);
}

void __wrap__ZN8TFT_eSPI5beginEh(TFT_eSPI *t, uint8_t c) {
    __real__ZN8TFT_eSPI5beginEh(t, c);
    found(t);
}

uint8_t __wrap__ZN8TFT_eSPI8getTouchEPtS0_t(TFT_eSPI *t, uint16_t *x, uint16_t *y, uint16_t z) {
    return overseerLinkTouch(x, y) ? 1U : __real__ZN8TFT_eSPI8getTouchEPtS0_t(t, x, y, z);
}
}
#endif
