#include <stdio.h>
#include <string.h>
#include "diagnostics_manager/crash_logic.h"

static int s_failed;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); s_failed++; } } while (0)

int main(void) {
    rlp_crash_rec_t r;
    memset(&r, 0, sizeof(r));
    CHECK(!rlp_crash_valid(&r)); /* Memory after a power cut */
    memset(&r, 0xFF, sizeof(r));
    CHECK(!rlp_crash_valid(&r));
    memset(&r, 0, sizeof(r));
    strcpy(r.why, "LoadProhibited");
    strcpy(r.task, "main");
    strcpy(r.version, "2.5.0 (abc1234)");
    r.pc = 0x400d1234;
    r.addr = 4;
    r.uptime_s = 77;
    r.trace[0] = 0x400d1234;
    r.trace[1] = 0x400d5678;
    rlp_crash_seal(&r);
    CHECK(rlp_crash_valid(&r));
    char t[512];
    const size_t n = rlp_crash_format(&r, "2026-01-02 03:04", t, sizeof(t));
    CHECK(n == strlen(t));
    CHECK(strcmp(t, "OverSeer 2.5.0 (abc1234) crashed on 2026-01-02 03:04\nWhy: LoadProhibited\nTask: main, core 0, after 77 s\n"
                    "At: 0x400d1234, address 0x00000004\nBacktrace: 0x400d1234 0x400d5678\n") == 0);
    for (size_t i = 0; i < sizeof(r); ++i) { /* Another program used the memory */
        rlp_crash_rec_t b = r;
        ((unsigned char *)&b)[i] ^= 1U;
        CHECK(!rlp_crash_valid(&b));
    }
    memset(r.why, 'x', sizeof(r.why)); /* No end: not used, although the sum is right */
    rlp_crash_seal(&r);
    CHECK(!rlp_crash_valid(&r));
    r.why[sizeof(r.why) - 1U] = '\0';
    memset(r.task, 'y', sizeof(r.task) - 1U);
    memset(r.version, 'z', sizeof(r.version) - 1U);
    for (int i = 0; i < (int)RLP_CRASH_DEPTH; ++i) r.trace[i] = 0x40080000U + (unsigned)i;
    rlp_crash_seal(&r);
    CHECK(rlp_crash_valid(&r));
    CHECK(rlp_crash_format(&r, "2026-01-02 03:04", t, sizeof(t)) < sizeof(t) - 1U); /* The longest one fits */
    for (size_t cap = 1; cap < sizeof(t); ++cap) {
        memset(t, 'q', sizeof(t));
        const size_t l = rlp_crash_format(&r, "", t, cap);
        CHECK(l < cap && t[l] == '\0' && t[cap] == 'q');
    }
    printf("crash logic: %d failed\n", s_failed);
    return s_failed != 0;
}
