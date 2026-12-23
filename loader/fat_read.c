#include "fat_read.h"

#include <string.h>

#define NO_SECTOR 0xFFFFFFFFU

static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return le16(p) | (le16(p + 2) << 16); }

static bool is_volume(const uint8_t *b) {
    const uint32_t spc = b[13];
    return (b[0] == 0xEBU || b[0] == 0xE9U) && le16(b + 11) == FR_SECTOR && spc != 0U &&
           (spc & (spc - 1U)) == 0U && le16(b + 14) != 0U && (b[16] == 1U || b[16] == 2U);
}

bool fr_mount(fr_fs_t *fs, fr_read_fn read) {
    memset(fs, 0, sizeof(*fs));
    fs->read = read;
    fs->cached = NO_SECTOR;
    uint8_t *b = fs->sec;
    uint32_t at = 0U;
    if (!read(0U, b) || b[510] != 0x55U || b[511] != 0xAAU) return false;
    if (!is_volume(b)) {
        uint32_t start[4];
        for (int i = 0; i < 4; ++i) start[i] = b[446 + 16 * i + 4] ? le32(b + 446 + 16 * i + 8) : 0U;
        for (int i = 0; i < 4 && at == 0U; ++i) {
            if (start[i] != 0U && read(start[i], b) && b[510] == 0x55U && b[511] == 0xAAU && is_volume(b)) at = start[i];
        }
        if (at == 0U) return false;
    }
    const uint32_t reserved = le16(b + 14), fats = b[16], root_entries = le16(b + 17);
    uint32_t total = le16(b + 19);
    if (total == 0U) total = le32(b + 32);
    fs->fat_sectors = le16(b + 22);
    if (fs->fat_sectors == 0U) fs->fat_sectors = le32(b + 36);
    fs->per_cluster = b[13];
    fs->root_cluster = le32(b + 44);
    fs->root_sectors = (root_entries * 32U + FR_SECTOR - 1U) / FR_SECTOR;
    fs->fat_lba = at + reserved;
    if (fs->fat_sectors == 0U || fs->fat_sectors > 0x1000000U) return false;
    const uint32_t meta = reserved + fats * fs->fat_sectors + fs->root_sectors;
    if (total <= meta) return false;
    fs->root_lba = at + reserved + fats * fs->fat_sectors;
    fs->data_lba = at + meta;
    fs->clusters = (total - meta) / fs->per_cluster;
    fs->fat32 = fs->clusters >= 65525U;
    if (!fs->fat32 && (fs->clusters < 4085U || fs->root_sectors == 0U)) return false; /* FAT12 */
    return fs->clusters + 2U <= fs->fat_sectors * (fs->fat32 ? 128U : 256U);
}

/* 0: end of the chain or an error */
static uint32_t next_cluster(fr_fs_t *fs, uint32_t c) {
    if (c < 2U || c >= fs->clusters + 2U) return 0U;
    const uint32_t per = fs->fat32 ? 128U : 256U;
    const uint32_t lba = fs->fat_lba + c / per;
    if (fs->cached != lba) {
        fs->cached = NO_SECTOR;
        if (!fs->read(lba, fs->fat)) return 0U;
        fs->cached = lba;
    }
    const uint32_t n = fs->fat32 ? le32(fs->fat + 4U * (c % per)) & 0x0FFFFFFFU : le16(fs->fat + 2U * (c % per));
    return n >= 2U && n < fs->clusters + 2U ? n : 0U;
}

static void short_name(const char *in, uint8_t out[11]) {
    memset(out, ' ', 11);
    for (int i = 0; *in != '\0' && i < 11; ++in) {
        if (*in == '.') i = 8;
        else out[i++] = (uint8_t)*in;
    }
}

/* cluster 0: the root folder of a FAT16 card */
static bool find(fr_fs_t *fs, uint32_t cluster, const char *name, bool want_dir, fr_file_t *out) {
    uint8_t want[11];
    short_name(name, want);
    const bool fixed = cluster == 0U;
    uint32_t steps = 0U;
    do {
        const uint32_t base = fixed ? fs->root_lba : fs->data_lba + (cluster - 2U) * fs->per_cluster;
        const uint32_t count = fixed ? fs->root_sectors : fs->per_cluster;
        for (uint32_t s = 0U; s < count; ++s) {
            if (!fs->read(base + s, fs->sec)) return false;
            for (const uint8_t *e = fs->sec; e < fs->sec + FR_SECTOR; e += 32) {
                if (e[0] == 0U) return false;
                if (e[0] == 0xE5U || (e[11] & 0x08U) != 0U) continue; /* Deleted, label or long name */
                if (((e[11] & 0x10U) != 0U) != want_dir || memcmp(e, want, 11) != 0) continue;
                out->cluster = le16(e + 26) | (fs->fat32 ? le16(e + 20) << 16 : 0U);
                out->in_cluster = 0U;
                out->left = le32(e + 28);
                return out->cluster >= 2U && out->cluster < fs->clusters + 2U;
            }
        }
        cluster = fixed ? 0U : next_cluster(fs, cluster);
    } while (cluster != 0U && ++steps < 4096U);
    return false;
}

bool fr_open(fr_fs_t *fs, const char *dir, const char *name, fr_file_t *out, uint32_t *size) {
    fr_file_t d;
    if (!find(fs, fs->fat32 ? fs->root_cluster : 0U, dir, true, &d)) return false;
    if (!find(fs, d.cluster, name, false, out)) return false;
    *size = out->left;
    return true;
}

bool fr_next(fr_fs_t *fs, fr_file_t *f, uint8_t *buf) {
    if (f->left == 0U || f->cluster == 0U) return false;
    if (f->in_cluster == fs->per_cluster) {
        f->cluster = next_cluster(fs, f->cluster);
        f->in_cluster = 0U;
        if (f->cluster == 0U) return false;
    }
    if (!fs->read(fs->data_lba + (f->cluster - 2U) * fs->per_cluster + f->in_cluster, buf)) return false;
    f->in_cluster++;
    f->left -= f->left < FR_SECTOR ? f->left : FR_SECTOR;
    return true;
}
