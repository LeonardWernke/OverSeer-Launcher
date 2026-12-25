#pragma once
#include <stdint.h>

#define RLP_SMALL_NUMBER_MAX 24

double __wrap_strtod(const char *s, char **end);
int rlp_small_number(double v, char out[RLP_SMALL_NUMBER_MAX]);
