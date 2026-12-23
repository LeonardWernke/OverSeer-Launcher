#pragma once
#include <stddef.h>
#define MBEDTLS_MD_SHA256 6
int mbedtls_pkcs5_pbkdf2_hmac_ext(int md, const unsigned char *pw, size_t pwlen, const unsigned char *salt, size_t slen,
                                  unsigned int rounds, unsigned int klen, unsigned char *out);
