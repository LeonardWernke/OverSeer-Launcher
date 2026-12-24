/* Decimal numbers for cJSON in 1 KB. The C library's strtod(), %g and sscanf("%lg") take 14 KB more and are
 * exact to the last bit. The launcher's JSON holds whole numbers: sizes, counts, percentages and switches.
 * firmware/main/CMakeLists.txt puts __wrap_strtod() in place of strtod(). _printf_float() and _scanf_float()
 * replace the parts of the C library with the same names. scripts/host_tests.py forbids %f, %e and %g elsewhere. */
#include "system_manager/small_numbers.h"

double __wrap_strtod(const char *s, char **end) {
    const char *p = s;
    while (*p == ' ' || (*p >= '\t' && *p <= '\r')) ++p;
    const int minus = *p == '-';
    if (*p == '-' || *p == '+') ++p;
    double v = 0.0;
    int digits = 0, exp = 0;
    for (; *p >= '0' && *p <= '9'; ++p, ++digits) v = v * 10.0 + (*p - '0');
    if (*p == '.') {
        ++p;
        for (; *p >= '0' && *p <= '9'; ++p, ++digits, --exp) v = v * 10.0 + (*p - '0');
    }
    if (digits == 0) p = s;
    if (digits > 0 && (*p == 'e' || *p == 'E')) {
        const char *q = p + 1;
        const int down = *q == '-';
        if (*q == '-' || *q == '+') ++q;
        if (*q >= '0' && *q <= '9') {
            int e = 0;
            for (; *q >= '0' && *q <= '9'; ++q) if (e < 1000) e = e * 10 + (*q - '0');
            exp += down ? -e : e;
            p = q;
        }
    }
    double by = 1.0;
    for (int n = exp < 0 ? -exp : exp; n > 0 && by < 1e300; --n) by *= 10.0;
    if (v != 0.0) v = exp < 0 ? v / by : v * by;
    if (end) *end = (char *)p;
    return minus ? -v : v;
}

/* Text of the whole part, without a final 0. Returns the length. Too large for 64 bits: 0 */
int rlp_small_number(double v, char out[RLP_SMALL_NUMBER_MAX]) {
    char rev[20];
    int n = 0, len = 0;
    const int minus = v < 0.0;
    if (minus) v = -v;
    uint64_t u = v < 9.0e18 ? (uint64_t)v : 0U;
    do {
        rev[n++] = (char)('0' + (int)(u % 10U));
        u /= 10U;
    } while (u > 0U);
    if (minus && !(n == 1 && rev[0] == '0')) out[len++] = '-';
    while (n > 0) out[len++] = rev[--n];
    return len;
}

#ifdef ESP_PLATFORM
#include <stdarg.h>
#include <stdio.h>
#include <sys/reent.h>

struct _prt_data_t;
struct _scan_data_t;
int _printf_float(struct _reent *r, struct _prt_data_t *data, FILE *fp,
                  int (*put)(struct _reent *, FILE *, const char *, size_t), va_list *ap);
int _scanf_float(struct _reent *r, struct _scan_data_t *data, FILE *fp, va_list *ap);

int _printf_float(struct _reent *r, struct _prt_data_t *data, FILE *fp,
                  int (*put)(struct _reent *, FILE *, const char *, size_t), va_list *ap) {
    (void)data;
    char t[RLP_SMALL_NUMBER_MAX];
    const int n = rlp_small_number(va_arg(*ap, double), t);
    return put(r, fp, t, (size_t)n) == 0 ? n : -1;
}

/* "No number here". cJSON reads back what it printed; then it prints once more with more digits: the same. */
int _scanf_float(struct _reent *r, struct _scan_data_t *data, FILE *fp, va_list *ap) {
    (void)r;
    (void)data;
    (void)fp;
    (void)ap;
    return 1;
}
#endif
