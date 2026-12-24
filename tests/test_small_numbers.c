/* small_numbers.c against the C library, for what the launcher's JSON holds */
#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "system_manager/small_numbers.h"

static void reads(const char *s) {
    char *a, *b;
    const double want = strtod(s, &a), got = __wrap_strtod(s, &b);
    assert(a == b);
    assert(got == want || fabs(got - want) <= fabs(want) * 1e-14);
    if (!strpbrk(s, ".eE") && strlen(s) < 16U) assert(got == want);
}

static void prints(double v) {
    char want[40], got[RLP_SMALL_NUMBER_MAX + 1];
    snprintf(want, sizeof(want), "%.0f", v);
    got[rlp_small_number(v, got)] = '\0';
    assert(strcmp(want, got) == 0);
}

int main(void) {
    static const char *const kText[] = {
        "0", "-0", "1", "-1", "+7", "42,", "100}", " 12", "4294967295", "2147483648", "9007199254740991", "1.5", "-0.25",
        "3.14159", "1e3", "1E+3", "25e-1", "1e", "1e+", "1ex", "-", "+", "", ".", ".5", "5.", "abc", "-x", "1.2.3", "0.0e5",
        "12345678901234567890", "1e300", "1e-300", "0e999",
    };
    for (size_t i = 0; i < sizeof(kText) / sizeof(kText[0]); ++i) reads(kText[i]);
    char t[40];
    unsigned seed = 1U;
    for (int i = 0; i < 200000; ++i) {
        seed = seed * 1103515245U + 12345U;
        snprintf(t, sizeof(t), "%s%u", i & 1 ? "-" : "", seed);
        reads(t);
        prints((double)seed);
        prints(-(double)seed);
        prints((double)seed * 65536.0);
    }
    prints(0.0);
    prints(4294967295.0);
    prints(9007199254740991.0);
    puts("PASS small_numbers");
    return 0;
}
