#pragma once

#include <stddef.h>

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

#ifdef __cplusplus
}
#endif
