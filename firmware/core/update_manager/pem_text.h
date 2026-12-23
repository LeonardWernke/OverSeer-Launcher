#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A P-256 public key PEM is about 178 bytes. Buffers of this size live on task stacks: keep it small. */
#define RLP_PEM_MAX 512

/*
 * Copy a pasted PEM in canonical form: CR removed, outer whitespace trimmed, one final newline.
 * The key fingerprint is the SHA-256 of these bytes, so it must not depend on how the text was pasted.
 * Returns false if the result does not fit in cap (including the terminating NUL) or is empty.
 */
bool rlp_pem_normalize(const char *in, size_t len, uint8_t *out, size_t cap, size_t *out_len);
