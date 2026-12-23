#include "ui_text.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* FontAwesome codepoints compiled into LVGL 8.3 stock Montserrat fonts
 * (from managed_components/lvgl__lvgl/src/font/lv_symbol_def.h).
 * Sorted ascending for binary search. U+2022 (LV_SYMBOL_BULLET) is handled
 * explicitly; U+F8FF (LV_SYMBOL_DUMMY) is not in the font and is excluded. */
static const uint16_t k_lv_symbol_cps[] = {
    0xF001U, /* LV_SYMBOL_AUDIO */
    0xF008U, /* LV_SYMBOL_VIDEO */
    0xF00BU, /* LV_SYMBOL_LIST */
    0xF00CU, /* LV_SYMBOL_OK */
    0xF00DU, /* LV_SYMBOL_CLOSE */
    0xF011U, /* LV_SYMBOL_POWER */
    0xF013U, /* LV_SYMBOL_SETTINGS */
    0xF015U, /* LV_SYMBOL_HOME */
    0xF019U, /* LV_SYMBOL_DOWNLOAD */
    0xF01CU, /* LV_SYMBOL_DRIVE */
    0xF021U, /* LV_SYMBOL_REFRESH */
    0xF026U, /* LV_SYMBOL_MUTE */
    0xF027U, /* LV_SYMBOL_VOLUME_MID */
    0xF028U, /* LV_SYMBOL_VOLUME_MAX */
    0xF03EU, /* LV_SYMBOL_IMAGE */
    0xF043U, /* LV_SYMBOL_TINT */
    0xF048U, /* LV_SYMBOL_PREV */
    0xF04BU, /* LV_SYMBOL_PLAY */
    0xF04CU, /* LV_SYMBOL_PAUSE */
    0xF04DU, /* LV_SYMBOL_STOP */
    0xF051U, /* LV_SYMBOL_NEXT */
    0xF052U, /* LV_SYMBOL_EJECT */
    0xF053U, /* LV_SYMBOL_LEFT */
    0xF054U, /* LV_SYMBOL_RIGHT */
    0xF067U, /* LV_SYMBOL_PLUS */
    0xF068U, /* LV_SYMBOL_MINUS */
    0xF06EU, /* LV_SYMBOL_EYE_OPEN */
    0xF070U, /* LV_SYMBOL_EYE_CLOSE */
    0xF071U, /* LV_SYMBOL_WARNING */
    0xF074U, /* LV_SYMBOL_SHUFFLE */
    0xF077U, /* LV_SYMBOL_UP */
    0xF078U, /* LV_SYMBOL_DOWN */
    0xF079U, /* LV_SYMBOL_LOOP */
    0xF07BU, /* LV_SYMBOL_DIRECTORY */
    0xF093U, /* LV_SYMBOL_UPLOAD */
    0xF095U, /* LV_SYMBOL_CALL */
    0xF0C4U, /* LV_SYMBOL_CUT */
    0xF0C5U, /* LV_SYMBOL_COPY */
    0xF0C7U, /* LV_SYMBOL_SAVE */
    0xF0C9U, /* LV_SYMBOL_BARS */
    0xF0E0U, /* LV_SYMBOL_ENVELOPE */
    0xF0E7U, /* LV_SYMBOL_CHARGE */
    0xF0EAU, /* LV_SYMBOL_PASTE */
    0xF0F3U, /* LV_SYMBOL_BELL */
    0xF11CU, /* LV_SYMBOL_KEYBOARD */
    0xF124U, /* LV_SYMBOL_GPS */
    0xF158U, /* LV_SYMBOL_FILE */
    0xF1EBU, /* LV_SYMBOL_WIFI */
    0xF240U, /* LV_SYMBOL_BATTERY_FULL */
    0xF241U, /* LV_SYMBOL_BATTERY_3 */
    0xF242U, /* LV_SYMBOL_BATTERY_2 */
    0xF243U, /* LV_SYMBOL_BATTERY_1 */
    0xF244U, /* LV_SYMBOL_BATTERY_EMPTY */
    0xF287U, /* LV_SYMBOL_USB */
    0xF293U, /* LV_SYMBOL_BLUETOOTH */
    0xF2EDU, /* LV_SYMBOL_TRASH */
    0xF304U, /* LV_SYMBOL_EDIT */
    0xF55AU, /* LV_SYMBOL_BACKSPACE */
    0xF7C2U, /* LV_SYMBOL_SD_CARD */
    0xF8A2U, /* LV_SYMBOL_NEW_LINE */
};

static bool is_lv_symbol(uint32_t cp) {
    if (cp < k_lv_symbol_cps[0] ||
        cp > k_lv_symbol_cps[sizeof(k_lv_symbol_cps) / sizeof(k_lv_symbol_cps[0]) - 1]) {
        return false;
    }
    size_t lo = 0;
    size_t hi = sizeof(k_lv_symbol_cps) / sizeof(k_lv_symbol_cps[0]);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint32_t v = k_lv_symbol_cps[mid];
        if (v == cp) return true;
        if (v < cp) lo = mid + 1;
        else hi = mid;
    }
    return false;
}

static bool is_cont(uint8_t b) {
    return (b & 0xC0U) == 0x80U;
}

/* Decodes one UTF-8 codepoint without reading past NUL.
 * Returns number of bytes consumed (>= 1), or 0 on end-of-string.
 * Sets *valid to false for malformed or truncated sequences. */
static size_t utf8_decode(const uint8_t *p, uint32_t *out_cp, bool *valid) {
    uint8_t b0 = p[0];
    if (b0 == 0) {
        *out_cp = 0;
        *valid = false;
        return 0;
    }
    if (b0 < 0x80U) {
        *out_cp = b0;
        *valid = true;
        return 1;
    }
    if (b0 >= 0xC2U && b0 <= 0xDFU) {
        uint8_t b1 = p[1];
        if (is_cont(b1)) {
            *out_cp = ((uint32_t)(b0 & 0x1FU) << 6) | (uint32_t)(b1 & 0x3FU);
            *valid = true;
            return 2;
        }
        *valid = false;
        return 1;
    }
    if (b0 >= 0xE0U && b0 <= 0xEFU) {
        uint8_t b1 = p[1];
        if (is_cont(b1)) {
            uint8_t b2 = p[2];
            if (is_cont(b2)) {
                if (!(b0 == 0xE0U && b1 < 0xA0U) && !(b0 == 0xEDU && b1 >= 0xA0U)) {
                    *out_cp = ((uint32_t)(b0 & 0x0FU) << 12) |
                              ((uint32_t)(b1 & 0x3FU) << 6) |
                              (uint32_t)(b2 & 0x3FU);
                    *valid = true;
                    return 3;
                }
            }
        }
        *valid = false;
        return 1;
    }
    if (b0 >= 0xF0U && b0 <= 0xF4U) {
        uint8_t b1 = p[1];
        if (is_cont(b1)) {
            uint8_t b2 = p[2];
            if (is_cont(b2)) {
                uint8_t b3 = p[3];
                if (is_cont(b3)) {
                    if (!(b0 == 0xF0U && b1 < 0x90U) && !(b0 == 0xF4U && b1 > 0x8FU)) {
                        *out_cp = ((uint32_t)(b0 & 0x07U) << 18) |
                                  ((uint32_t)(b1 & 0x3FU) << 12) |
                                  ((uint32_t)(b2 & 0x3FU) << 6) |
                                  (uint32_t)(b3 & 0x3FU);
                        *valid = true;
                        return 4;
                    }
                }
            }
        }
        *valid = false;
        return 1;
    }
    *valid = false;
    return 1;
}

static bool should_drop(uint32_t cp) {
    if (cp == '\r') return true;
    if (cp < 0x20U && cp != '\n' && cp != '\t') return true;
    if (cp >= 0x7FU && cp <= 0x9FU) return true;
    /* Soft hyphen, CGJ, ALM, MVS, zero-width & bidi controls, BOM */
    if (cp == 0x00ADU || cp == 0x034FU || cp == 0x061CU || cp == 0x180EU || cp == 0xFEFFU) {
        return true;
    }
    if (cp >= 0x200BU && cp <= 0x200FU) return true;
    if (cp >= 0x202AU && cp <= 0x202EU) return true;
    if (cp >= 0x2060U && cp <= 0x206FU) return true;
    /* Variation selectors */
    if (cp >= 0xFE00U && cp <= 0xFE0FU) return true;
    if (cp >= 0xE0100U && cp <= 0xE01EFU) return true;
    /* Combining diacritical marks */
    if (cp >= 0x0300U && cp <= 0x036FU) return true;
    if (cp >= 0x1AB0U && cp <= 0x1AFFU) return true;
    if (cp >= 0x1DC0U && cp <= 0x1DFFU) return true;
    if (cp >= 0x20D0U && cp <= 0x20FFU) return true;
    if (cp >= 0xFE20U && cp <= 0xFE2FU) return true;
    return false;
}

static bool is_unicode_space(uint32_t cp) {
    if (cp == '\t' || cp == 0x00A0U || cp == 0x1680U ||
        cp == 0x2028U || cp == 0x2029U || cp == 0x202FU ||
        cp == 0x205FU || cp == 0x3000U) {
        return true;
    }
    return (cp >= 0x2000U && cp <= 0x200AU);
}

static const char *latin1_letter(uint32_t cp) {
    static const char *const k_latin1[64] = {
        "A",  "A",  "A",  "A",  "A",  "A",  "AE", "C",  /* C0-C7 */
        "E",  "E",  "E",  "E",  "I",  "I",  "I",  "I",  /* C8-CF */
        "D",  "N",  "O",  "O",  "O",  "O",  "O",  "x",  /* D0-D7 (D7=mult) */
        "O",  "U",  "U",  "U",  "U",  "Y",  "TH", "ss", /* D8-DF */
        "a",  "a",  "a",  "a",  "a",  "a",  "ae", "c",  /* E0-E7 */
        "e",  "e",  "e",  "e",  "i",  "i",  "i",  "i",  /* E8-EF */
        "d",  "n",  "o",  "o",  "o",  "o",  "o",  NULL, /* F0-F7 (F7=div) */
        "o",  "u",  "u",  "u",  "u",  "y",  "th", "y",  /* F8-FF */
    };
    if (cp >= 0x00C0U && cp <= 0x00FFU) {
        return k_latin1[cp - 0x00C0U];
    }
    return NULL;
}

static const char *latin_ext_a(uint32_t cp) {
    static const char *const k_ext_a[128] = {
        "A",  "a",  "A",  "a",  "A",  "a",  "C",  "c",  /* 0100-0107 */
        "C",  "c",  "C",  "c",  "C",  "c",  "D",  "d",  /* 0108-010F */
        "D",  "d",  "E",  "e",  "E",  "e",  "E",  "e",  /* 0110-0117 */
        "E",  "e",  "E",  "e",  "G",  "g",  "G",  "g",  /* 0118-011F */
        "G",  "g",  "G",  "g",  "H",  "h",  "H",  "h",  /* 0120-0127 */
        "I",  "i",  "I",  "i",  "I",  "i",  "I",  "i",  /* 0128-012F */
        "I",  "i",  "IJ", "ij", "J",  "j",  "K",  "k",  /* 0130-0137 */
        "k",  "L",  "l",  "L",  "l",  "L",  "l",  "L",  /* 0138-013F */
        "l",  "L",  "l",  "N",  "n",  "N",  "n",  "N",  /* 0140-0147 */
        "n",  "n",  "N",  "n",  "O",  "o",  "O",  "o",  /* 0148-014F */
        "O",  "o",  "OE", "oe", "R",  "r",  "R",  "r",  /* 0150-0157 */
        "R",  "r",  "S",  "s",  "S",  "s",  "S",  "s",  /* 0158-015F */
        "S",  "s",  "T",  "t",  "T",  "t",  "T",  "t",  /* 0160-0167 */
        "U",  "u",  "U",  "u",  "U",  "u",  "U",  "u",  /* 0168-016F */
        "U",  "u",  "U",  "u",  "W",  "w",  "Y",  "y",  /* 0170-0177 */
        "Y",  "Z",  "z",  "Z",  "z",  "Z",  "z",  "s",  /* 0178-017F */
    };
    if (cp >= 0x0100U && cp <= 0x017FU) {
        return k_ext_a[cp - 0x0100U];
    }
    return NULL;
}

static const char *map_replacement(uint32_t cp) {
    if (is_unicode_space(cp)) return " ";

    /* Dashes and minus sign */
    if ((cp >= 0x2010U && cp <= 0x2015U) || cp == 0x2212U ||
        cp == 0xFE58U || cp == 0xFE63U || cp == 0xFF0DU) {
        return "-";
    }
    /* Curly single quotes / prime */
    if ((cp >= 0x2018U && cp <= 0x201BU) || cp == 0x2032U) return "'";
    /* Curly double quotes / double prime */
    if ((cp >= 0x201CU && cp <= 0x201FU) || cp == 0x2033U) return "\"";
    /* Ellipsis */
    if (cp == 0x2026U) return "...";
    /* Arrows */
    if (cp == 0x2190U || cp == 0x21D0U || cp == 0x27F5U) return "<-";
    if (cp == 0x2192U || cp == 0x21D2U || cp == 0x27F6U) return "->";
    if (cp == 0x2191U || cp == 0x21D1U) return "^";
    if (cp == 0x2193U || cp == 0x21D3U) return "v";
    /* Common symbols */
    if (cp == 0x00A9U) return "(c)";
    if (cp == 0x00AEU) return "(r)";
    if (cp == 0x2122U) return "(tm)";

    const char *rep = latin1_letter(cp);
    if (rep) return rep;
    return latin_ext_a(cp);
}

size_t rlp_ui_text_sanitize(char *dst, size_t dst_size, const char *src) {
    if (!dst || dst_size == 0) return 0;
    if (!src) {
        dst[0] = '\0';
        return 0;
    }

    const uint8_t *p = (const uint8_t *)src;
    size_t out = 0;
    size_t max_out = dst_size - 1;
    bool prev_q = false;

    while (*p != 0) {
        uint32_t cp = 0;
        bool valid = false;
        size_t consumed = utf8_decode(p, &cp, &valid);
        if (consumed == 0) break;

        if (!valid) {
            p += consumed;
            continue;
        }

        if ((cp >= 0x20U && cp <= 0x7EU) || cp == '\n' ||
            cp == 0x00B0U || cp == 0x2022U || is_lv_symbol(cp)) {
            if (out + consumed > max_out) break;
            memcpy(dst + out, p, consumed);
            out += consumed;
            prev_q = false;
            p += consumed;
            continue;
        }

        if (should_drop(cp)) {
            p += consumed;
            continue;
        }

        const char *rep = map_replacement(cp);
        if (rep) {
            size_t rlen = strlen(rep);
            if (out + rlen > max_out) break;
            memcpy(dst + out, rep, rlen);
            out += rlen;
            prev_q = false;
            p += consumed;
            continue;
        }

        if (!prev_q) {
            if (out + 1 > max_out) break;
            dst[out++] = '?';
            prev_q = true;
        }
        p += consumed;
    }

    dst[out] = '\0';
    return out;
}

void rlp_ui_ascii_bar(char *dst, size_t dst_size, unsigned percent) {
    if (!dst || dst_size == 0U) return;
    dst[0] = '\0';
    if (dst_size < 4U) return;
    if (percent > 100U) percent = 100U;
    size_t cells = dst_size - 3U;
    size_t full = (cells * percent) / 100U;
    dst[0] = '[';
    memset(dst + 1, '#', full);
    memset(dst + 1 + full, '-', cells - full);
    dst[cells + 1U] = ']';
    dst[cells + 2U] = '\0';
}
