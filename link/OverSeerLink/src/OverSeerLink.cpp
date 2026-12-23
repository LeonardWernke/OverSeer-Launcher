#include "OverSeerLink.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <esp_random.h>
#include <esp_system.h>
#include "link_page.h"
#include "link_screen.h"
#include "live_logic.h"

#ifndef OVERSEER_LINK_PORT
#define OVERSEER_LINK_PORT 8088
#endif
#ifndef OVERSEER_LINK_RAW_X0 /* The usual values for these boards */
#define OVERSEER_LINK_RAW_X0 200
#define OVERSEER_LINK_RAW_X1 3700
#define OVERSEER_LINK_RAW_Y0 240
#define OVERSEER_LINK_RAW_Y1 3800
#endif

#define MAX_W       480U
#define MAX_BANDS   64U
#define SLICE_MS    12U    /* The app waits this long at most for the picture, each time */
#define TOUCH_MS    50U    /* Each state of the mouse lasts at least this long */
#define REQUEST_MS  2000U
#define SESSION_MS  1800000U
#define PIN_SHOW_MS 10000U
#define MAX_BAD     5U

static const link_screen_t *s_scr;
static bool       s_ready, s_inside;
static TaskHandle_t s_task;

static WiFiServer s_srv(OVERSEER_LINK_PORT);
static bool       s_srv_on;
static WiFiClient s_cl;
static enum { IDLE, READING, PICTURE } s_state;
static char       s_rq[1024];
static size_t     s_len;
static uint32_t   s_since;
static uint8_t    s_band, s_bands;
static bool       s_all;
static uint32_t   s_hash[MAX_BANDS];

static char       s_pin[13], s_token[33];
static uint32_t   s_token_ms, s_bad_ms, s_wait_ms;
static uint8_t    s_bad;
static uint16_t  *s_under;
static uint32_t   s_shown_ms;

static rlp_live_input_t s_in;
static uint32_t   s_step_ms;
static bool       s_seen;

void overseerLinkScreen(const link_screen_t *s) { s_scr = s; }

/* ---- Touch and keys ---- */

static void step_input(void) {
    const uint32_t now = millis();
    if (now - s_step_ms < TOUCH_MS) return;
    if (s_in.down && !s_seen && now - s_step_ms < 1000U) return; /* The app has not looked yet */
    const bool was = s_in.down;
    if (s_in.count == 0U && !was) return;
    if (s_in.count > 0U || was) rlp_live_step(&s_in, now);
    if (s_in.down != was) {
        s_seen = false;
        s_step_ms = now;
    }
}

bool overseerLinkTouch(uint16_t *x, uint16_t *y) {
    /* Apps ask twice in a row, first "touched?" and then "where?": both get the same answer. */
    static uint32_t s_asked_ms;
    const uint32_t now = millis();
    if (now - s_asked_ms >= 5U) step_input();
    s_asked_ms = now;
    if (!s_in.down) return false;
    s_seen = true;
    if (x) *x = (uint16_t)s_in.x;
    if (y) *y = (uint16_t)s_in.y;
    return true;
}

char overseerLinkKey(void) {
    step_input();
    return (char)rlp_live_next_key(&s_in);
}

/* ---- PIN on the screen, drawn without changing any text setting of the app ---- */

#define PIN_SCALE 4
#define PIN_H     (9 * PIN_SCALE)

static int pin_w(void) { return ((int)strlen(s_pin) * 4 + 3) * PIN_SCALE; }

static void hide_pin(void) {
    if (!s_under) return;
    s_scr->write(0, 0, pin_w(), PIN_H, s_under);
    free(s_under);
    s_under = NULL;
}

static void show_pin(void) {
#ifndef OVERSEER_LINK_PIN
    static const uint16_t kDigits[10] = { /* 3 x 5 dots each */
        075557, 026227, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717,
    };
    if (s_under) return;
    s_under = (uint16_t *)malloc((size_t)pin_w() * PIN_H * 2U);
    if (!s_under) return;
    s_scr->read(0, 0, pin_w(), PIN_H, s_under);
    s_scr->fill(0, 0, pin_w(), PIN_H, 0x0000);
    for (int i = 0; s_pin[i]; ++i) {
        for (int b = 0; b < 15; ++b) {
            if (kDigits[s_pin[i] - '0'] & (1U << (14 - b))) {
                s_scr->fill((2 + i * 4 + b % 3) * PIN_SCALE, (2 + b / 3) * PIN_SCALE, PIN_SCALE, PIN_SCALE, 0x07FF);
            }
        }
    }
    s_shown_ms = millis();
#endif
}

/* ---- Web server: one short request at a time, always from the task of loop() ---- */

static void answer(int code, const char *type, const char *body) {
    char h[200];
    snprintf(h, sizeof(h), "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
             "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n",
             code, code == 200 ? "OK" : "Error", type, (unsigned)strlen(body));
    s_cl.write((const uint8_t *)h, strlen(h));
    s_cl.write((const uint8_t *)body, strlen(body));
}

static bool same_secret(const char *a, const char *b) {
    const size_t n = strlen(b);
    if (n == 0U || strlen(a) != n) return false;
    uint8_t d = 0;
    for (size_t i = 0; i < n; ++i) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0U;
}

static bool signed_in(void) {
    if (!s_token[0] || millis() - s_token_ms > SESSION_MS) return false;
    const char *h = strstr(s_rq, "\r\nX-Link: ");
    if (!h) h = strstr(s_rq, "\r\nx-link: ");
    if (!h) return false;
    char t[33];
    strlcpy(t, h + 10, sizeof(t));
    if (!same_secret(t, s_token)) return false;
    s_token_ms = millis();
    return true;
}

static void sign_in(const char *pin) {
    if (s_wait_ms && millis() - s_bad_ms < s_wait_ms) {
        char m[24];
        snprintf(m, sizeof(m), "Wait %u s", (unsigned)((s_wait_ms - (millis() - s_bad_ms)) / 1000U + 1U));
        answer(429, "text/plain", m);
        return;
    }
    if (!same_secret(pin, s_pin)) {
        if (s_bad < 12U) s_bad++;
        s_bad_ms = millis();
        s_wait_ms = s_bad >= MAX_BAD ? 60000U << (s_bad - MAX_BAD < 6U ? s_bad - MAX_BAD : 6U) : 0U;
        answer(401, "text/plain", "Wrong PIN");
        return;
    }
    s_bad = 0;
    s_wait_ms = 0;
    for (int i = 0; i < 4; ++i) snprintf(s_token + i * 8, 9, "%08x", (unsigned)esp_random());
    s_token_ms = millis();
    hide_pin();
    answer(200, "text/plain", s_token);
}

/* OverSeer is in the first app slot, the app in the second one. */
static bool to_overseer(void) {
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    return p && p != esp_ota_get_running_partition() && esp_ota_set_boot_partition(p) == ESP_OK;
}

/* "1 x y;" pressed or moved, "0 x y;" released, "2 key;" */
static void take_input(char *b) {
    const int w = s_scr->width(), h = s_scr->height();
    for (char *save = NULL, *t = strtok_r(b, ";", &save); t; t = strtok_r(NULL, ";", &save)) {
        int k = 0, x = 0, y = 0;
        const int n = sscanf(t, "%d %d %d", &k, &x, &y);
        rlp_live_ev_t e = {};
        if (n == 2 && k == 2 && rlp_live_key_ok(x)) {
            e.type = RLP_LIVE_EV_KEY;
            e.key = (uint8_t)x;
        } else if (n == 3 && (k == 0 || k == 1)) {
            e.type = k ? RLP_LIVE_EV_DOWN : RLP_LIVE_EV_UP;
            e.x = (int16_t)constrain(x, 0, w - 1);
            e.y = (int16_t)constrain(y, 0, h - 1);
        } else {
            continue;
        }
        rlp_live_push(&s_in, &e);
    }
}

static void start_picture(void) {
    const unsigned w = s_scr->width(), h = s_scr->height();
    static unsigned last_w;
    s_all = strstr(s_rq, "all=1") != NULL || last_w != w;
    last_w = w;
    s_bands = (uint8_t)((h + RLP_LIVE_LINES - 1U) / RLP_LIVE_LINES);
    if (w > MAX_W || s_bands > MAX_BANDS) {
        answer(500, "text/plain", "Screen too large");
        return;
    }
    static const char head[] = "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
                               "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
    const uint8_t p[8] = { 0, 2, (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8), 0, 0 };
    s_cl.write((const uint8_t *)head, sizeof(head) - 1U);
    s_cl.write(p, sizeof(p));
    s_band = 0;
    s_state = PICTURE;
}

/* Reads the picture back from the display, some lines at a time, and sends what changed. */
static void go_on_with_picture(void) {
    const uint32_t t0 = millis();
    const unsigned w = s_scr->width(), h = s_scr->height();
    uint16_t *px = (uint16_t *)malloc(w * RLP_LIVE_LINES * 2U);
    uint8_t *out = (uint8_t *)malloc(4U + RLP_LIVE_PACK_MAX(w * RLP_LIVE_LINES));
    const bool ok = px && out;
    while (ok && s_band < s_bands && millis() - t0 < SLICE_MS && s_cl.connected()) {
        const unsigned y = s_band * RLP_LIVE_LINES;
        const unsigned lines = y + RLP_LIVE_LINES <= h ? RLP_LIVE_LINES : h - y;
        if (y >= h) break; /* Turned in between */
        s_scr->read(0, y, w, lines, px);
        uint32_t hash = 2166136261U;
        for (size_t i = 0; i < w * lines; ++i) hash = (hash ^ px[i]) * 16777619U;
        if (s_all || hash != s_hash[s_band]) {
            s_hash[s_band] = hash;
            const size_t n = rlp_live_pack((const uint8_t *)px, w * lines, out + 4, RLP_LIVE_PACK_MAX(w * RLP_LIVE_LINES));
            out[0] = s_band;
            out[1] = (uint8_t)lines;
            out[2] = (uint8_t)n;
            out[3] = (uint8_t)(n >> 8);
            if (s_cl.write(out, n + 4U) != n + 4U) {
                s_hash[s_band] = ~hash;
                s_cl.stop();
            }
        }
        s_band++;
    }
    free(px);
    free(out);
    if (!ok || s_band >= s_bands || !s_cl.connected()) s_state = IDLE;
}

/* False: more bytes are needed. */
static bool handle(void) {
    char *body = strstr(s_rq, "\r\n\r\n");
    if (!body) return false;
    body += 4;
    const char *cl = strcasestr(s_rq, "\r\nContent-Length:");
    const size_t want = cl && cl < body ? strtoul(cl + 17, NULL, 10) : 0U;
    if (want > sizeof(s_rq) - 1U - (size_t)(body - s_rq)) {
        answer(413, "text/plain", "Too long");
        return true;
    }
    if (s_len < (size_t)(body - s_rq) + want) return false;
    s_rq[(size_t)(body - s_rq) + want] = '\0';

    if (strncmp(s_rq, "GET / ", 6) == 0) answer(200, "text/html; charset=utf-8", LINK_PAGE);
    else if (strncmp(s_rq, "POST /pin ", 10) == 0) { show_pin(); answer(200, "text/plain", ""); }
    else if (strncmp(s_rq, "POST /login ", 12) == 0) sign_in(body);
    else if (strncmp(s_rq, "GET /screen", 11) != 0 && strncmp(s_rq, "POST /input ", 12) != 0 &&
             strncmp(s_rq, "POST /home ", 11) != 0) answer(404, "text/plain", "Not found");
    else if (!signed_in()) answer(401, "text/plain", "Enter the PIN");
    else if (s_rq[0] == 'G') start_picture();
    else if (s_rq[6] == 'i') { take_input(body); answer(200, "text/plain", ""); }
    else if (to_overseer()) {
        answer(200, "text/plain", "");
        s_cl.flush();
        s_cl.stop();
        delay(300);
        esp_restart();
    } else answer(500, "text/plain", "OverSeer was not found. Press RESET on the board.");
    return true;
}

static void serve(void) {
    if (WiFi.getMode() == WIFI_OFF || (WiFi.status() != WL_CONNECTED && (WiFi.getMode() & WIFI_AP) == 0)) return;
    if (!s_srv_on) {
        s_srv.begin();
        s_srv.setNoDelay(true);
        s_srv_on = true;
        Serial.printf("[link] http://%s:%u/\n", WiFi.localIP().toString().c_str(), (unsigned)OVERSEER_LINK_PORT);
    }
    if (s_state == PICTURE) {
        go_on_with_picture();
        if (s_state == IDLE) s_cl.stop();
        return;
    }
    if (s_state == IDLE) {
        s_cl = s_srv.available();
        if (!s_cl) return;
        s_len = 0;
        s_since = millis();
        s_state = READING;
    }
    while (s_cl.available() > 0 && s_len < sizeof(s_rq) - 1U) {
        const int n = s_cl.read((uint8_t *)s_rq + s_len, sizeof(s_rq) - 1U - s_len);
        if (n <= 0) break;
        s_len += (size_t)n;
    }
    s_rq[s_len] = '\0';
    const bool done = handle();
    if (s_state == PICTURE) return;
    if (done || s_len >= sizeof(s_rq) - 1U || millis() - s_since > REQUEST_MS || !s_cl.connected()) {
        if (!done && s_len >= sizeof(s_rq) - 1U) answer(431, "text/plain", "Too long");
        s_cl.stop();
        s_state = IDLE;
    }
}

void overseerLinkPoll(void) {
    if (!s_scr || s_inside) return;
    s_inside = true;
    if (!s_pin[0]) {
#ifdef OVERSEER_LINK_PIN
        strlcpy(s_pin, OVERSEER_LINK_PIN, sizeof(s_pin));
#else
        snprintf(s_pin, sizeof(s_pin), "%06u", (unsigned)(esp_random() % 1000000U));
#endif
#ifdef OVERSEER_LINK_SSID
        if (WiFi.getMode() == WIFI_OFF) WiFi.begin(OVERSEER_LINK_SSID, OVERSEER_LINK_PASS);
#endif
    }
    if (s_under && millis() - s_shown_ms > PIN_SHOW_MS) hide_pin();
    step_input();
    serve();
    s_inside = false;
}

/* ---- The calls that wrap.py sends here. Weak: an app does not have all of them. ---- */

struct link_point_t { int16_t x, y, z; }; /* Like TS_Point */

/* The app turns raw values into positions itself, so this goes the other way. It aims at the middle of
 * the pixel, because the app rounds down. */
static int16_t raw_touch(long pos, long size, long from, long to) {
    return (int16_t)(from + (2 * pos + 1) * (to - from) / (2 * size));
}

extern "C" {
void __real__Z5setupv(void) __attribute__((weak));
void __real__Z4loopv(void) __attribute__((weak));
void __real_delay(uint32_t ms) __attribute__((weak));
bool __real__ZN19XPT2046_Touchscreen7touchedEv(void *t) __attribute__((weak));
bool __real__ZN19XPT2046_Touchscreen11tirqTouchedEv(void *t) __attribute__((weak));
link_point_t __real__ZN19XPT2046_Touchscreen8getPointEv(void *t) __attribute__((weak));

void __wrap__Z5setupv(void) {
    __real__Z5setupv();
    s_task = xTaskGetCurrentTaskHandle();
    s_ready = true;
}

void __wrap__Z4loopv(void) {
    __real__Z4loopv();
    overseerLinkPoll();
}

/* Apps that wait in loop() stay reachable. Other tasks must not touch the display. */
void __wrap_delay(uint32_t ms) {
    if (!s_ready || s_inside || ms < 2U || xTaskGetCurrentTaskHandle() != s_task) {
        __real_delay(ms);
        return;
    }
    const uint32_t t0 = millis();
    do {
        overseerLinkPoll();
        const uint32_t gone = millis() - t0;
        if (gone >= ms) break;
        __real_delay(ms - gone < 5U ? ms - gone : 5U);
    } while (millis() - t0 < ms);
}

bool __wrap__ZN19XPT2046_Touchscreen7touchedEv(void *t) {
    return overseerLinkTouch(NULL, NULL) || __real__ZN19XPT2046_Touchscreen7touchedEv(t);
}

bool __wrap__ZN19XPT2046_Touchscreen11tirqTouchedEv(void *t) {
    return overseerLinkTouch(NULL, NULL) || __real__ZN19XPT2046_Touchscreen11tirqTouchedEv(t);
}

link_point_t __wrap__ZN19XPT2046_Touchscreen8getPointEv(void *t) {
    uint16_t x, y;
    if (!s_scr || !overseerLinkTouch(&x, &y)) return __real__ZN19XPT2046_Touchscreen8getPointEv(t);
    link_point_t p;
    p.x = raw_touch(x, s_scr->width(), OVERSEER_LINK_RAW_X0, OVERSEER_LINK_RAW_X1);
    p.y = raw_touch(y, s_scr->height(), OVERSEER_LINK_RAW_Y0, OVERSEER_LINK_RAW_Y1);
    p.z = 2000;
    return p;
}
}
