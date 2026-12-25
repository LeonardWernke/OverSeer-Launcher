#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Sanitize UTF-8 text to glyphs supported by stock LVGL Montserrat 12/14/20.
 *
 * Always NUL-terminates when dst != NULL && dst_size > 0, never writes past
 * dst_size, and never splits a multibyte UTF-8 character. NULL src yields "".
 * Returns the number of bytes written (excluding the trailing NUL).
 */
size_t rlp_ui_text_sanitize(char *dst, size_t dst_size, const char *src);

/**
 * Write a text progress bar such as "[####----]" that fills dst (dst_size - 1
 * characters). percent is capped at 100. Needs dst_size >= 4.
 */
void rlp_ui_ascii_bar(char *dst, size_t dst_size, unsigned percent);

/** Mix two 0xRRGGBB colours: pct_b percent of b, the rest a. */
uint32_t rlp_ui_mix_rgb(uint32_t a, uint32_t b, uint8_t pct_b);

/** Contrast of two 0xRRGGBB colours, times 10 (10..210). Close to the WCAG ratio, with a gamma of 2. */
unsigned rlp_ui_contrast10(uint32_t a, uint32_t b);

/** Move col towards black or white until it has min10 contrast on both backgrounds, as far as possible. */
uint32_t rlp_ui_readable(uint32_t col, uint32_t bg1, uint32_t bg2, unsigned min10);

#ifdef __cplusplus
}
#endif
