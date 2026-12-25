#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ui_text.h"

static void expect_eq(const char *in, const char *want) {
    char buf[256];
    memset(buf, 0xA5, sizeof(buf));
    size_t n = rlp_ui_text_sanitize(buf, sizeof(buf), in);
    assert(n == strlen(want));
    assert(buf[n] == '\0');
    assert(strcmp(buf, want) == 0);
}

static void test_null_and_tiny_buffers(void) {
    char buf[16];

    assert(rlp_ui_text_sanitize(NULL, 16, "abc") == 0);
    assert(rlp_ui_text_sanitize(buf, 0, "abc") == 0);

    memset(buf, 0x5A, sizeof(buf));
    assert(rlp_ui_text_sanitize(buf, 1, "abc") == 0);
    assert(buf[0] == '\0');
    assert((unsigned char)buf[1] == 0x5A);

    memset(buf, 0x5A, sizeof(buf));
    assert(rlp_ui_text_sanitize(buf, sizeof(buf), NULL) == 0);
    assert(buf[0] == '\0');

    /* Never split a 3-byte LVGL symbol (U+F1EB = EF 87 AB). */
    const char *wifi = "A\xEF\x87\xAB" "B";
    memset(buf, 0x5A, sizeof(buf));
    size_t n = rlp_ui_text_sanitize(buf, 4, wifi); /* space for 3 bytes + NUL */
    assert(n == 1 && strcmp(buf, "A") == 0);
    assert((unsigned char)buf[4] == 0x5A);

    memset(buf, 0x5A, sizeof(buf));
    n = rlp_ui_text_sanitize(buf, 5, wifi); /* exact fit for 'A' + WIFI + NUL */
    assert(n == 4 && strcmp(buf, "A\xEF\x87\xAB") == 0);
    assert((unsigned char)buf[5] == 0x5A);

    /* Never split multi-byte replacement ("..."). */
    memset(buf, 0x5A, sizeof(buf));
    n = rlp_ui_text_sanitize(buf, 3, "\xE2\x80\xA6");
    assert(n == 0 && buf[0] == '\0');
    n = rlp_ui_text_sanitize(buf, 4, "\xE2\x80\xA6");
    assert(n == 3 && strcmp(buf, "...") == 0);

    printf("  PASS test_null_and_tiny_buffers\n");
}

static void test_kept_ascii_and_symbols(void) {
    /* Printable ASCII + newline kept; CRLF drops CR. */
    expect_eq("Hello\r\nWorld! ~", "Hello\nWorld! ~");

    /* Degree (U+00B0) and bullet (U+2022) kept. */
    expect_eq("25\xC2\xB0" "C \xE2\x80\xA2 ok", "25\xC2\xB0" "C \xE2\x80\xA2 ok");

    /* Symbols of the launcher's fonts kept verbatim: OK, WIFI, BACKSPACE, NEW_LINE. */
    expect_eq("\xEF\x80\x8C\xEF\x87\xAB\xEF\x95\x9A\xEF\xA2\xA2",
              "\xEF\x80\x8C\xEF\x87\xAB\xEF\x95\x9A\xEF\xA2\xA2");
    /* LVGL knows AUDIO and TRASH, but these fonts do not have them. */
    expect_eq("\xEF\x80\x81" "a" "\xEF\x8B\xAD", "?a?");

    /* Unknown private-use glyph (incl. U+F8FF LV_SYMBOL_DUMMY) becomes '?'. */
    expect_eq("\xEF\xA3\xBF", "?");
    expect_eq("\xEE\x80\x80", "?");

    printf("  PASS test_kept_ascii_and_symbols\n");
}

static void test_drops_spaces_and_punctuation(void) {
    /* Controls, zero-width, variation selector, BOM, combining mark dropped. */
    expect_eq("\xEF\xBB\xBF" "A\x01\x07\x7F" "\xC2\xAD" "\xE2\x80\x8B\xE2\x80\x8D\xEF\xB8\x8F" "e\xCC\x81" "B",
              "AeB");

    /* Tab and Unicode spaces become one ASCII space. */
    expect_eq("a\tb\xC2\xA0" "c\xE2\x80\x83" "d\xE3\x80\x80" "e", "a b c d e");

    /* Dashes, curly quotes, ellipsis, arrows, (c)/(r)/(tm), multiplication. */
    expect_eq("\xE2\x80\x93\xE2\x80\x94\xE2\x88\x92", "---");
    expect_eq("\xE2\x80\x98hi\xE2\x80\x99 \xE2\x80\x9Cyo\xE2\x80\x9D", "'hi' \"yo\"");
    expect_eq("wait\xE2\x80\xA6", "wait...");
    expect_eq("\xE2\x86\x92 \xE2\x86\x90 \xE2\x86\x91 \xE2\x86\x93", "-> <- ^ v");
    expect_eq("\xC2\xA9 \xC2\xAE \xE2\x84\xA2 3\xC3\x97" "4", "(c) (r) (tm) 3x4");

    printf("  PASS test_drops_spaces_and_punctuation\n");
}

static void test_latin_transliteration(void) {
    /* Latin-1 Supplement: cafe, uber, AE, ss, th */
    expect_eq("caf\xC3\xA9 \xC3\xBC" "ber \xC3\x86 \xC3\x9F \xC3\xBE \xC3\xB8 \xC3\xB1 \xC3\xA7",
              "cafe uber AE ss th o n c");

    /* Latin Extended-A: OE, oe, IJ, ij, L-stroke, z-caron, long s */
    expect_eq("\xC5\x92\xC5\x93\xC4\xB2\xC4\xB3\xC5\x81\xC5\x82\xC5\xBE\xC5\xBF\xC4\xB0\xC4\xB1",
              "OEoeIJijLlzsIi");

    printf("  PASS test_latin_transliteration\n");
}

static void test_emoji_runs_and_invalid_utf8(void) {
    /* Run of emojis + ZWJ sequence collapses to a single '?'. */
    expect_eq("Hi \xF0\x9F\x98\x80\xF0\x9F\x98\x81\xF0\x9F\x9A\x80!", "Hi ?!");
    expect_eq("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7", "?");
    /* Division sign (U+00F7) falls back to '?'. */
    expect_eq("6\xC3\xB7" "2", "6?2");

    /* Truncated/invalid UTF-8 sequences are dropped without reading past NUL. */
    expect_eq("\xC3", "");
    expect_eq("\xE2\x80", "");
    expect_eq("\xF0\x9F\x98", "");
    expect_eq("A\xFF\xFE" "B", "AB");
    expect_eq("X\xC3" "Y", "XY");
    expect_eq("\xC0\xAF" "ok", "ok");        /* Overlong */
    expect_eq("\xED\xA0\x80" "ok", "ok");    /* Surrogate */

    printf("  PASS test_emoji_runs_and_invalid_utf8\n");
}

static void test_ascii_bar(void) {
    char b[13];
    /* Colours */
    assert(rlp_ui_mix_rgb(0x000000U, 0xFFFFFFU, 0) == 0x000000U && rlp_ui_mix_rgb(0U, 0xFFFFFFU, 100) == 0xFFFFFFU);
    assert(rlp_ui_contrast10(0U, 0xFFFFFFU) == 210U && rlp_ui_contrast10(0x123456U, 0x123456U) == 10U);
    assert(rlp_ui_readable(0xF1F5F9U, 0x0B0F14U, 0x151C26U, 70U) == 0xF1F5F9U); /* Good already: unchanged */
    for (uint32_t c = 0; c <= 0xFFFFFFU; c += 0x0A1B2DU) { /* Any text on any one background */
        assert(rlp_ui_contrast10(rlp_ui_readable(c, c, c, 45U), c) >= 45U);
    }

    rlp_ui_ascii_bar(b, sizeof(b), 0);   assert(strcmp(b, "[----------]") == 0);
    rlp_ui_ascii_bar(b, sizeof(b), 55);  assert(strcmp(b, "[#####-----]") == 0);
    rlp_ui_ascii_bar(b, sizeof(b), 250); assert(strcmp(b, "[##########]") == 0);
    b[3] = 'x';
    rlp_ui_ascii_bar(b, 3, 50);          assert(b[0] == '\0' && b[3] == 'x');
    rlp_ui_ascii_bar(NULL, 9, 50);
    printf("  PASS test_ascii_bar\n");
}

int main(void) {
    printf("=== RL Phantom 2.4 UI Text Sanitizer Unit Tests ===\n");
    test_null_and_tiny_buffers();
    test_kept_ascii_and_symbols();
    test_drops_spaces_and_punctuation();
    test_latin_transliteration();
    test_emoji_runs_and_invalid_utf8();
    test_ascii_bar();
    printf("ALL UI TEXT SANITIZER TESTS PASSED!\n");
    return 0;
}
