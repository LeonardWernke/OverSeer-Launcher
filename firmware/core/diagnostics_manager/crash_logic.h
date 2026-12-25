#pragma once
/* What the crash handler keeps in memory over the restart, and the text that is made of it. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RLP_CRASH_DEPTH 12U

typedef struct {
    uint32_t magic;
    uint32_t pc, addr;      /* Where it happened, and the address that was wrong */
    uint32_t uptime_s;
    uint32_t trace[RLP_CRASH_DEPTH]; /* Callers, 0: no more */
    uint32_t core;
    char     why[96];       /* Name of the exception, or the text of abort() */
    char     task[16];
    char     version[32];
    uint32_t crc;           /* Of all before it: an app may have used this memory meanwhile */
} rlp_crash_rec_t;

void   rlp_crash_seal(rlp_crash_rec_t *r);
bool   rlp_crash_valid(const rlp_crash_rec_t *r);
/* when: the time as text, or empty. Returns the length. */
size_t rlp_crash_format(const rlp_crash_rec_t *r, const char *when, char *out, size_t cap);
