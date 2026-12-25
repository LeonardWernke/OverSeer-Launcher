#pragma once
/* A code of the logs as words for people: PENDING_VERIFY becomes Pending verify. The logs keep the code, tools read it. */
#include <ctype.h>
#include <stddef.h>
#include <string.h>

/* Returns out. first: starts with a capital */
static inline const char *rlp_plain_code(char *out, size_t cap, const char *code, _Bool first) {
    static const char kKeep[][7] = { "HW", "FW", "JSON", "SHA256" };
    size_t n = 0;
    while (*code && n + 1U < cap) {
        const size_t len = strcspn(code, "_ ");
        _Bool keep = 0;
        for (size_t i = 0; i < sizeof(kKeep) / sizeof(kKeep[0]); ++i) keep |= strlen(kKeep[i]) == len && strncmp(code, kKeep[i], len) == 0;
        for (size_t i = 0; i < len && n + 1U < cap; ++i) {
            out[n] = (keep || (first && n == 0U)) ? code[i] : (char)tolower((unsigned char)code[i]);
            ++n;
        }
        code += len;
        if (*code && n + 1U < cap) { out[n++] = ' '; ++code; }
    }
    out[n] = '\0';
    return out;
}
