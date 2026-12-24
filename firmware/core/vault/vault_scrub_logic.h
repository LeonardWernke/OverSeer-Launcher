#pragma once
/*
 * Overwrites what is deleted but still in flash. Bits only go from 1 to 0, so nothing has to be erased
 * or moved, no free space is needed, and all of it can run again after a power cut.
 * No ESP-IDF here: tests/test_vault_scrub.c runs it on the PC.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RLP_SCRUB_SECTOR 4096U

/* Offsets count from the start of the area. True: it worked. */
typedef struct {
    bool (*read)(void *arg, uint32_t at, void *out, size_t len);
    bool (*write)(void *arg, uint32_t at, const void *data, size_t len);
    bool (*erase)(void *arg, uint32_t at); /* One sector */
    void *arg;
} rlp_scrub_io_t;

/* NVS must be closed. buf: one sector. *cleaned: entries and sectors that were overwritten. */
bool rlp_scrub_nvs(const rlp_scrub_io_t *io, uint32_t size, uint8_t *buf, uint32_t *cleaned);
/* SPIFFS with 256 byte pages and 4 KB blocks, not mounted. */
bool rlp_scrub_spiffs(const rlp_scrub_io_t *io, uint32_t size, uint8_t *buf, uint32_t *cleaned);

typedef struct {
    const uint8_t *data;
    size_t         len;  /* 6 to 64 */
    uint32_t       tail; /* This many bytes behind the start belong to it, too */
} rlp_scrub_needle_t;

typedef struct { uint32_t from, to; } rlp_scrub_area_t; /* to: the first byte behind it */

/* Looks for old copies. Those outside of the used areas are erased, with their whole sectors.
 * *left: how many are in used areas and stay. buf: one sector + 64 bytes. */
bool rlp_scrub_copies(const rlp_scrub_io_t *io, uint32_t size, const rlp_scrub_needle_t *needles, size_t count,
                      const rlp_scrub_area_t *used, size_t used_count, uint8_t *buf, uint32_t *erased, uint32_t *left);
