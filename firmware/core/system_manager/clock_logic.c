#include "system_manager/clock_logic.h"

#include <stdio.h>

/* The position is saved in settings: add new zones at the end only. */
static const rlp_clock_zone_t k_zones[] = {
    { "UTC",         "UTC0" },
    { "Honolulu",    "HST10" },
    { "Anchorage",   "AKST9AKDT,M3.2.0,M11.1.0" },
    { "Los Angeles", "PST8PDT,M3.2.0,M11.1.0" },
    { "Phoenix",     "MST7" },
    { "Denver",      "MST7MDT,M3.2.0,M11.1.0" },
    { "Chicago",     "CST6CDT,M3.2.0,M11.1.0" },
    { "New York",    "EST5EDT,M3.2.0,M11.1.0" },
    { "Halifax",     "AST4ADT,M3.2.0,M11.1.0" },
    { "Sao Paulo",   "<-03>3" },
    { "London",      "GMT0BST,M3.5.0/1,M10.5.0" },
    { "Berlin",      "CET-1CEST,M3.5.0,M10.5.0/3" },
    { "Athens",      "EET-2EEST,M3.5.0/3,M10.5.0/4" },
    { "Moscow",      "MSK-3" },
    { "Dubai",       "<+04>-4" },
    { "Karachi",     "PKT-5" },
    { "Delhi",       "IST-5:30" },
    { "Dhaka",       "<+06>-6" },
    { "Bangkok",     "<+07>-7" },
    { "Singapore",   "<+08>-8" },
    { "Tokyo",       "JST-9" },
    { "Sydney",      "AEST-10AEDT,M10.1.0,M4.1.0/3" },
    { "Auckland",    "NZST-12NZDT,M9.5.0,M4.1.0/3" },
};
#define ZONE_COUNT (sizeof(k_zones) / sizeof(k_zones[0]))

/* 5 x 7 digits, one byte per row, left pixel in bit 4. The last one is a dash. */
static const uint8_t k_digits[11][RLP_CLOCK_ART_ROWS] = {
    { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },
    { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E },
    { 0x0E, 0x11, 0x01, 0x0E, 0x10, 0x10, 0x1F },
    { 0x0E, 0x11, 0x01, 0x06, 0x01, 0x11, 0x0E },
    { 0x11, 0x11, 0x11, 0x1F, 0x01, 0x01, 0x01 },
    { 0x1F, 0x10, 0x10, 0x1E, 0x01, 0x11, 0x0E },
    { 0x0E, 0x10, 0x10, 0x1E, 0x11, 0x11, 0x0E },
    { 0x1F, 0x01, 0x02, 0x04, 0x04, 0x04, 0x04 },
    { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E },
    { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x01, 0x0E },
    { 0x00, 0x00, 0x00, 0x0E, 0x00, 0x00, 0x00 },
};
#define DIGIT_DASH  10
#define DIGIT_BLANK 11

const rlp_clock_zone_t *rlp_clock_zone(uint32_t idx) {
    return &k_zones[idx < ZONE_COUNT ? idx : 0U];
}

uint32_t rlp_clock_zone_count(void) { return (uint32_t)ZONE_COUNT; }

static unsigned shown_hour(const struct tm *t, bool h12) {
    unsigned h = (unsigned)t->tm_hour % 24U;
    if (!h12) return h;
    return (h % 12U) ? (h % 12U) : 12U;
}

void rlp_clock_fmt_time(char *out, size_t out_sz, const struct tm *t, bool h12) {
    snprintf(out, out_sz, h12 ? "%u:%02u" : "%02u:%02u", shown_hour(t, h12), (unsigned)t->tm_min % 60U);
}

void rlp_clock_fmt_date(char *out, size_t out_sz, const struct tm *t, bool h12) {
    static const char days[] = "SunMonTueWedThuFriSat";
    static const char mons[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    snprintf(out, out_sz, "%.3s %u %.3s %u%s",
             &days[((unsigned)t->tm_wday % 7U) * 3U], (unsigned)t->tm_mday % 32U,
             &mons[((unsigned)t->tm_mon % 12U) * 3U], (unsigned)(t->tm_year + 1900) % 10000U,
             !h12 ? "" : (t->tm_hour >= 12 ? " PM" : " AM"));
}

void rlp_clock_fmt_art(char out[RLP_CLOCK_ART_SIZE], const struct tm *t, bool h12) {
    uint8_t d[4] = { DIGIT_DASH, DIGIT_DASH, DIGIT_DASH, DIGIT_DASH };
    if (t) {
        unsigned h = shown_hour(t, h12), m = (unsigned)t->tm_min % 60U;
        d[0] = (h12 && h < 10U) ? DIGIT_BLANK : (uint8_t)(h / 10U);
        d[1] = (uint8_t)(h % 10U);
        d[2] = (uint8_t)(m / 10U);
        d[3] = (uint8_t)(m % 10U);
    }
    char *p = out;
    for (int row = 0; row < RLP_CLOCK_ART_ROWS; ++row) {
        for (int i = 0; i < 4; ++i) {
            uint8_t bits = (d[i] == DIGIT_BLANK) ? 0U : k_digits[d[i]][row];
            for (int b = 4; b >= 0; --b) *p++ = ((bits >> b) & 1U) ? '#' : ' ';
            if (i < 3) *p++ = ' ';
            if (i == 1) {
                *p++ = (row == 2 || row == 4) ? '#' : ' ';
                *p++ = ' ';
            }
        }
        *p++ = (row == RLP_CLOCK_ART_ROWS - 1) ? '\0' : '\n';
    }
}
