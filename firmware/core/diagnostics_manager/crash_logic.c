#include "diagnostics_manager/crash_logic.h"

#include <stdio.h>
#include <string.h>
#include "configuration_manager/config_logic.h"

#define MAGIC 0x48535243U

void rlp_crash_seal(rlp_crash_rec_t *r) {
    r->magic = MAGIC;
    r->crc = rlp_crc32_compute(r, offsetof(rlp_crash_rec_t, crc));
}

static bool ends(const char *s, size_t cap) { return memchr(s, '\0', cap) != NULL; }

bool rlp_crash_valid(const rlp_crash_rec_t *r) {
    return r->magic == MAGIC && r->crc == rlp_crc32_compute(r, offsetof(rlp_crash_rec_t, crc)) &&
           ends(r->why, sizeof(r->why)) && ends(r->task, sizeof(r->task)) && ends(r->version, sizeof(r->version));
}

size_t rlp_crash_format(const rlp_crash_rec_t *r, const char *when, char *out, size_t cap) {
    int n = snprintf(out, cap, "OverSeer %s crashed%s%s\nWhy: %s\nTask: %s, core %lu, after %lu s\nAt: 0x%08lx, address 0x%08lx\nBacktrace:",
                     r->version, when[0] ? " on " : "", when, r->why, r->task, (unsigned long)r->core,
                     (unsigned long)r->uptime_s, (unsigned long)r->pc, (unsigned long)r->addr);
    size_t at = n < 0 ? 0U : (size_t)n < cap ? (size_t)n : cap - 1U;
    for (size_t i = 0; i < RLP_CRASH_DEPTH && r->trace[i] != 0U && at + 13U < cap; ++i) {
        at += (size_t)snprintf(out + at, cap - at, " 0x%08lx", (unsigned long)r->trace[i]);
    }
    if (at + 1U < cap) {
        out[at++] = '\n';
        out[at] = '\0';
    }
    return at;
}
