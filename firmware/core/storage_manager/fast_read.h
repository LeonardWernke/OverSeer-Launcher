#pragma once
/* For files that are read from start to end. The C library reads through a buffer of 128 bytes, however
 * much fread() asks for, and the card then has to send the same sector four times. With this buffer it
 * sends eight sectors at once. Without memory for it, reading is slow but still works. */
#include <stdio.h>

#define RLP_FAST_FILE_BUF 4096U

static inline FILE *rlp_open_fast(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) setvbuf(f, NULL, _IOFBF, RLP_FAST_FILE_BUF);
    return f;
}
