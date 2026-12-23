#pragma once
/* Reads one file at a time from a FAT16 or FAT32 card, front to back. Read only, 8.3 names. */
#include <stdbool.h>
#include <stdint.h>

#define FR_SECTOR 512U

typedef bool (*fr_read_fn)(uint32_t lba, uint8_t *buf);

typedef struct {
    fr_read_fn read;
    bool       fat32;
    uint32_t   per_cluster; /* Sectors */
    uint32_t   fat_lba;
    uint32_t   fat_sectors;
    uint32_t   root_lba;     /* FAT16 */
    uint32_t   root_sectors; /* FAT16 */
    uint32_t   root_cluster; /* FAT32 */
    uint32_t   data_lba;
    uint32_t   clusters;
    uint32_t   cached;       /* FAT sector in buf */
    uint8_t    fat[FR_SECTOR];
    uint8_t    sec[FR_SECTOR];
} fr_fs_t;

typedef struct {
    uint32_t cluster;
    uint32_t in_cluster; /* Next sector in this cluster */
    uint32_t left;       /* Bytes */
} fr_file_t;

bool fr_mount(fr_fs_t *fs, fr_read_fn read);
bool fr_open(fr_fs_t *fs, const char *dir, const char *name, fr_file_t *out, uint32_t *size);
/* Next sector of the file. False at the end or after an error. */
bool fr_next(fr_fs_t *fs, fr_file_t *f, uint8_t *buf);
