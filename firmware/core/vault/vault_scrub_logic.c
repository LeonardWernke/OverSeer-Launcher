#include "vault/vault_scrub_logic.h"

#include <string.h>

#define NVS_ENTRIES 126U
#define NVS_ENTRY   32U
#define NVS_DATA    64U /* Behind the page header and the entry states */

static bool all(const uint8_t *p, size_t n, uint8_t v) {
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != v) return false;
    }
    return true;
}

static uint32_t word(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* As esp_rom_crc32_le() with 0xffffffff, which NVS uses. */
static uint32_t nvs_crc(const uint8_t *p, size_t n) {
    uint32_t c = 0;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320U & (0U - (c & 1U)));
    }
    return ~c;
}

bool rlp_scrub_nvs(const rlp_scrub_io_t *io, uint32_t size, uint8_t *buf, uint32_t *cleaned) {
    static const uint8_t kZero[NVS_ENTRY] = {0};
    for (uint32_t at = 0; at + RLP_SCRUB_SECTOR <= size; at += RLP_SCRUB_SECTOR) {
        if (!io->read(io->arg, at, buf, RLP_SCRUB_SECTOR)) return false;
        const uint32_t state = word(buf);
        const bool known = (state == 0xFFFFFFFEU || state == 0xFFFFFFFCU || state == 0xFFFFFFF8U) &&
                           word(buf + 28) == nvs_crc(buf + 4, 24);
        if (!known) {
            /* Free for NVS: it erases such a page itself, but only when it needs one. */
            if (all(buf, RLP_SCRUB_SECTOR, 0xFF)) continue;
            if (!io->erase(io->arg, at)) return false;
            (*cleaned)++;
            continue;
        }
        for (uint32_t i = 0; i < NVS_ENTRIES; ++i) {
            const uint8_t st = (uint8_t)(buf[32U + i / 4U] >> (i % 4U * 2U)) & 3U;
            const uint32_t off = NVS_DATA + i * NVS_ENTRY;
            if (st != 0U || all(buf + off, NVS_ENTRY, 0)) continue; /* 0: erased */
            if (!io->write(io->arg, at + off, kZero, NVS_ENTRY)) return false;
            (*cleaned)++;
        }
    }
    return true;
}

bool rlp_scrub_spiffs(const rlp_scrub_io_t *io, uint32_t size, uint8_t *buf, uint32_t *cleaned) {
    static const uint8_t kZero[256] = {0};
    for (uint32_t at = 0; at + RLP_SCRUB_SECTOR <= size; at += RLP_SCRUB_SECTOR) {
        if (!io->read(io->arg, at, buf, RLP_SCRUB_SECTOR)) return false;
        /* The first page names the owner of each of the others. 0: deleted, 0xFFFF: free. */
        for (uint32_t p = 1; p < 16U; ++p) {
            const uint8_t *owner = buf + (p - 1U) * 2U;
            if (owner[0] != 0U || owner[1] != 0U || all(buf + p * 256U, 256U, 0)) continue;
            if (!io->write(io->arg, at + p * 256U, kZero, 256U)) return false;
            (*cleaned)++;
        }
    }
    return true;
}

static bool in_use(const rlp_scrub_area_t *used, size_t n, uint32_t from, uint32_t to) {
    for (size_t i = 0; i < n; ++i) {
        if (from < used[i].to && to > used[i].from) return true;
    }
    return false;
}

bool rlp_scrub_copies(const rlp_scrub_io_t *io, uint32_t size, const rlp_scrub_needle_t *needles, size_t count,
                      const rlp_scrub_area_t *used, size_t used_count, uint8_t *buf, uint32_t *erased, uint32_t *left) {
    bool first[256] = {false};
    for (size_t n = 0; n < count; ++n) first[needles[n].data[0]] = true;
    for (uint32_t at = 0; at < size; at += RLP_SCRUB_SECTOR) {
        /* A match may go on in the next sector. */
        const uint32_t len = size - at < RLP_SCRUB_SECTOR + 64U ? size - at : RLP_SCRUB_SECTOR + 64U;
        if (!io->read(io->arg, at, buf, len)) return false;
        for (uint32_t i = 0; i < RLP_SCRUB_SECTOR && i < len; ++i) {
            if (!first[buf[i]]) continue;
            for (size_t n = 0; n < count; ++n) {
                if (needles[n].len > len - i || memcmp(buf + i, needles[n].data, needles[n].len) != 0) continue;
                const uint32_t to = at + i + (uint32_t)needles[n].len + needles[n].tail;
                bool here = false;
                for (uint32_t s = at; s < to && s < size; s += RLP_SCRUB_SECTOR) {
                    if (in_use(used, used_count, s, s + RLP_SCRUB_SECTOR)) {
                        /* What only might be behind the start is no copy that was found. */
                        if (s < at + i + needles[n].len) (*left)++;
                    } else {
                        if (!io->erase(io->arg, s)) return false;
                        (*erased)++;
                        here |= s == at;
                    }
                }
                if (here) i = RLP_SCRUB_SECTOR; /* This sector is empty now */
                break;
            }
        }
    }
    return true;
}
