#pragma once
/* What the link needs from the display library of the app. Colours in px[]: 565, high byte first. */
#include <stddef.h>
#include <stdint.h>

struct link_screen_t {
    int  (*width)(void);
    int  (*height)(void);
    void (*read)(int x, int y, int w, int h, uint16_t *px);  /* Ignores a viewport of the app */
    void (*write)(int x, int y, int w, int h, uint16_t *px);
    void (*fill)(int x, int y, int w, int h, uint16_t color);
};

/* Called by the file of the library the app uses, when the display starts. */
void overseerLinkScreen(const link_screen_t *s);
