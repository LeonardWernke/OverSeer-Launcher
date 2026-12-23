/* Apps with Arduino_GFX ("GFX Library for Arduino"). It cannot read the display, so panel_read.h does. */
#if __has_include(<Arduino_GFX_Library.h>)
#include "link_screen.h"
#include <Arduino_GFX_Library.h>
#include "panel_read.h"

static Arduino_TFT *s_gfx;

static int  g_w(void) { return s_gfx->width(); }
static int  g_h(void) { return s_gfx->height(); }
static void g_write(int x, int y, int w, int h, uint16_t *p) { s_gfx->draw16bitBeRGBBitmap(x, y, p, w, h); }
static void g_fill(int x, int y, int w, int h, uint16_t c) { s_gfx->fillRect(x, y, w, h, c); }

static void g_read(int x, int y, int w, int h, uint16_t *p) {
    s_gfx->startWrite();
    s_gfx->writeAddrWindow(x, y, w, h); /* The library remembers the window, so it has to set it itself */
    s_gfx->endWrite();
    panel_read(p, (uint32_t)w * h);
}

extern "C" {
bool __real__ZN11Arduino_TFT5beginEi(Arduino_TFT *t, int32_t speed) __attribute__((weak));

bool __wrap__ZN11Arduino_TFT5beginEi(Arduino_TFT *t, int32_t speed) {
    static const link_screen_t kScreen = { g_w, g_h, g_read, g_write, g_fill };
    const bool ok = __real__ZN11Arduino_TFT5beginEi(t, speed);
    if (ok) {
        s_gfx = t;
        overseerLinkScreen(&kScreen);
    }
    return ok;
}
}
#endif
