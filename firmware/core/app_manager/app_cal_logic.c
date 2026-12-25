#include "app_manager/app_cal_logic.h"

#include <stdio.h>
#include <string.h>

#define WL_START   4096U /* Fresh wear levelling: one spare block, then the file system */
#define SEC        512U
#define ENTRY      32U
#define NAME_PARTS 3U    /* Entries for the long name, 13 letters each */
#define CHAIN_MAX  64U
#define FAT_END    0xFF0U

static const char k_name[] = "touch-calibration.properties";
static const char k_short[] = "TOUCH-~1PRO";

typedef struct {
    const rlp_cal_io_t *io;
    uint32_t fat, fat_len, fats, root, root_n, data, cluster, clusters;
} fs_t;

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

size_t rlp_cal_text(const uint16_t cal[4], char *out, size_t cap) {
    if (cal[1] <= cal[0] || cal[3] <= cal[2] || cal[1] > 4095U || cal[3] > 4095U) return 0U;
    /* Tactility scales raw values to 240 (short side) and 320 (wide side) first */
    const unsigned x0 = cal[2] * 240U / 4096U, x1 = cal[3] * 240U / 4096U;
    const unsigned y0 = cal[0] * 320U / 4096U, y1 = cal[1] * 320U / 4096U;
    if (x1 < x0 + 100U || y1 < y0 + 100U) return 0U;
    const int n = snprintf(out, cap, "enabled=1\nxMin=%u\nxMax=%u\nyMin=%u\nyMax=%u\n", x0, x1, y0, y1);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0U;
}

static bool get_fat(const fs_t *f, uint32_t c, uint32_t *next) {
    uint8_t b[2];
    if (!f->io->read(f->io->user, f->fat + c * 3U / 2U, b, 2U)) return false;
    *next = (c & 1U) ? (uint32_t)rd16(b) >> 4 : rd16(b) & 0xFFFU;
    return true;
}

static bool set_fat(const fs_t *f, uint32_t c, uint32_t v) {
    for (uint32_t k = 0; k < f->fats; ++k) {
        const uint32_t at = f->fat + k * f->fat_len + c * 3U / 2U;
        uint8_t b[2];
        if (!f->io->read(f->io->user, at, b, 2U)) return false;
        const uint32_t old = rd16(b);
        const uint32_t n = (c & 1U) ? (old & 0xFU) | (v << 4) : (old & 0xF000U) | v;
        b[0] = (uint8_t)n;
        b[1] = (uint8_t)(n >> 8);
        if (!f->io->write(f->io->user, at, b, 2U)) return false;
    }
    return true;
}

static uint32_t place(const fs_t *f, uint32_t c) { return f->data + (c - 2U) * f->cluster; }

static bool open_fs(fs_t *f, const rlp_cal_io_t *io) {
    uint8_t b[SEC];
    if (io->size < WL_START + 16U * SEC || !io->read(io->user, WL_START, b, SEC)) return false;
    if (b[510] != 0x55U || b[511] != 0xAAU || rd16(b + 11) != SEC || b[13] == 0U || b[16] == 0U || b[16] > 2U) return false;
    const uint32_t total = rd16(b + 19), res = rd16(b + 14);
    f->io = io;
    f->cluster = b[13] * SEC;
    f->fats = b[16];
    f->root_n = rd16(b + 17);
    f->fat_len = rd16(b + 22) * SEC;
    f->fat = WL_START + res * SEC;
    f->root = f->fat + f->fats * f->fat_len;
    f->data = f->root + f->root_n * ENTRY;
    const uint32_t end = WL_START + total * SEC;
    if (total == 0U || res == 0U || f->fat_len == 0U || end > io->size || f->data >= end) return false;
    f->clusters = (end - f->data) / f->cluster;
    return f->clusters > 0U && f->clusters < 4085U && (f->clusters + 2U) * 3U / 2U < f->fat_len; /* FAT12 */
}

static bool new_cluster(const fs_t *f, uint32_t *out, const void *text, size_t len, rlp_cal_err_t *err) {
    for (uint32_t c = 2U; c < f->clusters + 2U; ++c) {
        uint32_t v;
        *err = RLP_CAL_IO;
        if (!get_fat(f, c, &v)) return false;
        if (v != 0U) continue;
        uint8_t b[SEC];
        for (uint32_t i = 0; i < f->cluster; i += SEC) {
            memset(b, 0, sizeof(b));
            if (i == 0U && len > 0U) memcpy(b, text, len);
            if (!f->io->write(f->io->user, place(f, c) + i, b, SEC)) return false;
        }
        if (!set_fat(f, c, 0xFFFU)) return false;
        *out = c;
        return true;
    }
    *err = RLP_CAL_FULL;
    return false;
}

static void long_part(uint8_t e[ENTRY], uint32_t part, uint8_t sum) {
    static const uint8_t at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    memset(e, 0, ENTRY);
    e[0] = (uint8_t)(part + 1U) | (part + 1U == NAME_PARTS ? 0x40U : 0U);
    e[11] = 0x0FU;
    e[13] = sum;
    for (uint32_t i = 0; i < 13U; ++i) {
        const uint32_t k = part * 13U + i;
        const bool past = k >= sizeof(k_name); /* The end mark itself is a zero */
        e[at[i]] = past ? 0xFFU : (uint8_t)k_name[k];
        e[at[i] + 1U] = past ? 0xFFU : 0U;
    }
}

rlp_cal_err_t rlp_cal_add(const rlp_cal_io_t *io, const char *text, size_t len) {
    fs_t f;
    uint8_t e[ENTRY];
    if (len == 0U || len > SEC || !open_fs(&f, io)) return RLP_CAL_NOT_FAT;

    uint32_t dir = 0U;
    for (uint32_t i = 0; i < f.root_n && dir == 0U; ++i) {
        if (!io->read(io->user, f.root + i * ENTRY, e, ENTRY)) return RLP_CAL_IO;
        if (e[0] == 0U) break;
        if (memcmp(e, "SETTINGS   ", 11) == 0 && (e[11] & 0x10U)) dir = rd16(e + 26);
    }
    if (dir < 2U || dir >= f.clusters + 2U) return RLP_CAL_NOT_FAT;

    /* The end of the folder: four entries in a row are needed */
    const uint32_t per = f.cluster / ENTRY;
    uint32_t c = dir, first = 0U, last = 0U;
    bool found = false;
    for (uint32_t hops = 0; !found; ++hops) {
        if (hops >= CHAIN_MAX) return RLP_CAL_NOT_FAT;
        for (uint32_t i = 0; i < per && !found; ++i) {
            if (!io->read(io->user, place(&f, c) + i * ENTRY, e, ENTRY)) return RLP_CAL_IO;
            if (memcmp(e, k_short, 11) == 0) return RLP_CAL_EXISTS;
            if (e[0] == 0U) {
                found = true;
                first = i;
            }
        }
        last = c;
        uint32_t next;
        if (!get_fat(&f, c, &next)) return RLP_CAL_IO;
        if (found) break;
        if (next >= FAT_END) {
            found = true;
            first = per;
        } else if (next < 2U || next >= f.clusters + 2U) {
            return RLP_CAL_NOT_FAT;
        } else {
            c = next;
        }
    }

    rlp_cal_err_t err;
    uint32_t file, more = 0U;
    if (!new_cluster(&f, &file, text, len, &err)) return err;
    if (first + NAME_PARTS + 1U > per && !new_cluster(&f, &more, NULL, 0U, &err)) {
        set_fat(&f, file, 0U);
        return err;
    }

    uint8_t sum = 0U;
    for (uint32_t i = 0; i < 11U; ++i) sum = (uint8_t)(((sum & 1U) << 7) + (sum >> 1) + (uint8_t)k_short[i]);
    for (uint32_t k = 0; k <= NAME_PARTS; ++k) {
        if (k < NAME_PARTS) {
            long_part(e, NAME_PARTS - 1U - k, sum);
        } else {
            memset(e, 0, ENTRY);
            memcpy(e, k_short, 11);
            e[11] = 0x20U;
            e[26] = (uint8_t)file;
            e[27] = (uint8_t)(file >> 8);
            e[28] = (uint8_t)len;
            e[29] = (uint8_t)(len >> 8);
        }
        const uint32_t i = first + k;
        const uint32_t at = i < per ? place(&f, last) + i * ENTRY : place(&f, more) + (i - per) * ENTRY;
        if (!io->write(io->user, at, e, ENTRY)) return RLP_CAL_IO;
    }
    return more == 0U || set_fat(&f, last, more) ? RLP_CAL_OK : RLP_CAL_IO;
}

bool rlp_cal_touch(const uint16_t cal[4], bool inv_x, bool inv_y, bool swap, bool flipped, uint32_t out[2]) {
    static const int32_t kSide[2] = { 320, 240 };
    const bool inv[2] = { inv_x != flipped, inv_y != flipped };
    for (int i = 0; i < 2; ++i) {
        const int32_t lo = cal[2 * i], hi = cal[2 * i + 1];
        if (hi > 4095 || hi <= lo + 200) return false;
        const int32_t step = (hi - lo) * 256 / kSide[i];
        out[i] = (uint32_t)(inv[i] ? hi : lo) | (uint32_t)(inv[i] ? -step : step) << 16;
    }
    if (swap) out[0] |= 0x8000U;
    return true;
}
