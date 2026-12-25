#include "console_logic.h"

#include <stdlib.h>
#include <string.h>

void rlp_con_clear(rlp_con_line_t *l) {
    volatile char *p = l->text;
    for (size_t i = 0; i < sizeof(l->text); ++i) p[i] = '\0';
    l->len = 0;
    l->too_long = false;
}

rlp_con_ev_t rlp_con_feed(rlp_con_line_t *l, uint8_t c) {
    const bool after_cr = l->last_cr;
    l->last_cr = c == '\r';
    if (c == '\n' && after_cr) return RLP_CON_NOTHING; /* Windows ends a line with two characters */
    if (c == '\r' || c == '\n') {
        if (l->too_long) {
            rlp_con_clear(l);
            return RLP_CON_LONG;
        }
        l->text[l->len] = '\0';
        return RLP_CON_DONE;
    }
    if (c == 3U || c == 27U) {
        rlp_con_clear(l);
        return RLP_CON_CANCEL;
    }
    if (c == 8U || c == 127U) {
        if (l->len == 0U) return RLP_CON_NOTHING;
        uint8_t gone;
        do {
            gone = (uint8_t)l->text[--l->len];
            l->text[l->len] = '\0';
        } while (l->len > 0U && (gone & 0xC0U) == 0x80U); /* A character of UTF-8 goes as a whole */
        return RLP_CON_BACK;
    }
    if (c < 32U) return RLP_CON_NOTHING;
    if (l->len >= RLP_CON_LINE_MAX) {
        l->too_long = true;
        return RLP_CON_NOTHING;
    }
    l->text[l->len++] = (char)c;
    return RLP_CON_CHAR;
}

bool rlp_con_is(char *line, const char *cmd, char **arg) {
    while (*line == ' ') ++line;
    const size_t n = strlen(cmd);
    if (strncmp(line, cmd, n) != 0 || (line[n] != '\0' && line[n] != ' ')) return false;
    char *a = line + n;
    while (*a == ' ') ++a;
    char *end = a + strlen(a);
    while (end > a && end[-1] == ' ') *--end = '\0';
    if (arg) *arg = a;
    return true;
}

/* Without the pins of the flash chip, of the serial port, of USB, and BOOT. */
static bool pin_ok(long p, bool s3, bool input) {
    if (s3) return p >= 1 && p <= 48 && p != 19 && p != 20 && (p < 22 || p > 37) && p != 43 && p != 44;
    if (input && p >= 34 && p <= 39) return p != 37 && p != 38;
    return (p == 2 || p == 4 || p == 5 || (p >= 12 && p <= 19) || (p >= 21 && p <= 23) || (p >= 25 && p <= 27) ||
            p == 32 || p == 33);
}

bool rlp_con_unpack_pins(uint32_t packed, bool s3, int8_t out[4]) {
    if (packed == 0U) return false;
    for (int i = 0; i < 4; ++i) {
        const long p = (long)((packed >> (24 - 8 * i)) & 0xFFU);
        if (!pin_ok(p, s3, i == 1)) return false;
        out[i] = (int8_t)p;
        for (int k = 0; k < i; ++k) if (out[k] == out[i]) return false;
    }
    return true;
}

bool rlp_con_parse_pins(const char *s, bool s3, uint32_t *packed) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        char *end;
        const long p = strtol(s, &end, 10);
        if (end == s || p < 0 || p > 255) return false;
        v = (v << 8) | (uint32_t)p;
        s = end;
    }
    while (*s == ' ') ++s;
    int8_t pins[4];
    if (*s != '\0' || !rlp_con_unpack_pins(v, s3, pins)) return false;
    *packed = v;
    return true;
}

void rlp_con_plain(char *out, size_t cap, const char *in) {
    size_t n = 0;
    for (; *in != '\0' && n + 1U < cap; ++in) out[n++] = (uint8_t)*in < 32U || *in == 127 ? '?' : *in;
    if (cap > 0U) out[n] = '\0';
}
