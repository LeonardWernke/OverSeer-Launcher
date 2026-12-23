/* Host test of the loader's FAT reader and SHA-256, on small made-up cards. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "fat_read.h"
#include "sha256.h"

#define SECTORS 200U /* Stored ones; all others read as zero */
static struct { uint32_t lba; uint8_t d[512]; } s_disk[SECTORS];
static uint32_t s_used;
static uint32_t s_bad = 0xFFFFFFFFU;

static uint8_t *sec(uint32_t lba) {
    for (uint32_t i = 0; i < s_used; ++i) if (s_disk[i].lba == lba) return s_disk[i].d;
    assert(s_used < SECTORS);
    s_disk[s_used].lba = lba;
    memset(s_disk[s_used].d, 0, 512);
    return s_disk[s_used++].d;
}

static bool rd(uint32_t lba, uint8_t *buf) {
    if (lba == s_bad) return false;
    memset(buf, 0, 512);
    for (uint32_t i = 0; i < s_used; ++i) if (s_disk[i].lba == lba) memcpy(buf, s_disk[i].d, 512);
    return true;
}

static void p16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void p32(uint8_t *p, uint32_t v) { p16(p, v); p16(p + 2, v >> 16); }

static struct { bool f32; uint32_t part, fat, fatsz, root, data, spc; } g;

static void link_to(uint32_t c, uint32_t n) {
    if (g.f32) p32(sec(g.part + g.fat + c / 128U) + 4U * (c % 128U), n | 0xF0000000U); /* Top bits are reserved */
    else p16(sec(g.part + g.fat + c / 256U) + 2U * (c % 256U), n);
}

static uint32_t at(uint32_t c) { return g.part + g.data + (c - 2U) * g.spc; }

static void entry(uint8_t *e, const char *n11, uint8_t attr, uint32_t c, uint32_t size) {
    memcpy(e, n11, 11);
    e[11] = attr;
    p16(e + 20, c >> 16);
    p16(e + 26, c);
    p32(e + 28, size);
}

static uint8_t byte_of(uint32_t i) { return (uint8_t)(i * 7U + (i >> 9) * 13U); }

/* File of 5 clusters and a bit, in a broken order; folder with two clusters */
static void make(bool f32, uint32_t part) {
    memset(s_disk, 0, sizeof(s_disk));
    s_used = 0;
    s_bad = 0xFFFFFFFFU;
    g.f32 = f32;
    g.part = part;
    g.fat = f32 ? 32U : 1U;
    g.fatsz = f32 ? 1024U : 64U;
    g.spc = 4U;
    g.root = g.fat + 2U * g.fatsz;
    g.data = g.root + (f32 ? 0U : 32U);
    const uint32_t clusters = f32 ? 100000U : 16000U;
    if (part) {
        uint8_t *m = sec(0);
        m[446 + 16 + 4] = 0x0C; /* Second entry in use */
        p32(m + 446 + 16 + 8, part);
        m[510] = 0x55; m[511] = 0xAA;
    }
    uint8_t *b = sec(part);
    b[0] = 0xEB; b[2] = 0x90;
    p16(b + 11, 512);
    b[13] = (uint8_t)g.spc;
    p16(b + 14, g.fat);
    b[16] = 2;
    p16(b + 17, f32 ? 0 : 512);
    p32(b + 32, g.data + clusters * g.spc);
    p16(b + 22, f32 ? 0 : g.fatsz);
    p32(b + 36, f32 ? g.fatsz : 0);
    p32(b + 44, f32 ? 2 : 0);
    b[510] = 0x55; b[511] = 0xAA;

    const uint32_t eoc = f32 ? 0x0FFFFFFFU : 0xFFFFU;
    uint8_t *r = sec(f32 ? at(2) : part + g.root);
    if (f32) link_to(2, eoc);
    entry(r, "MYCARD     ", 0x08, 0, 0);
    entry(r + 32, "OVERSEER   ", 0x20, 9, 5); /* A file with the name of the folder */
    memset(r + 64, 'x', 32); r[64] = 0x41; r[64 + 11] = 0x0F;
    entry(r + 96, "OVERSEER   ", 0x10, 5, 0);
    link_to(5, 300);
    link_to(300, eoc);
    for (uint32_t s = 0; s < g.spc; ++s) {
        for (uint32_t i = 0; i < 16; ++i) entry(sec(at(5) + s) + 32U * i, "OTHER   BIN", 0x20, 6, 1);
    }
    entry(sec(at(5)) + 32, "\xE5" "OME    BIN", 0x20, 6, 1); /* Deleted */
    entry(sec(at(300) + 1), "HOME    BIN", 0x20, 400, 0);
    for (uint32_t i = 0; i < 16; ++i) entry(sec(at(300)) + 32U * i, "OTHER   BIN", 0x20, 6, 1);
    entry(sec(at(300) + 1), "HOME    BIN", 0x20, 400, 5U * 2048U + 700U);
    const uint32_t chain[] = { 400, 401, 20, 777, 21, 22 };
    for (uint32_t i = 0; i < 6; ++i) {
        link_to(chain[i], i < 5 ? chain[i + 1] : eoc);
        for (uint32_t s = 0; s < g.spc; ++s) {
            uint8_t *d = sec(at(chain[i]) + s);
            for (uint32_t k = 0; k < 512; ++k) d[k] = byte_of(i * 2048U + s * 512U + k);
        }
    }
}

static void check(bool f32, uint32_t part) {
    static fr_fs_t fs;
    fr_file_t f;
    uint32_t size = 0;
    uint8_t buf[512];
    make(f32, part);
    assert(fr_mount(&fs, rd) && fs.fat32 == f32);
    assert(!fr_open(&fs, "OVERSEER", "APP.BIN", &f, &size));
    assert(!fr_open(&fs, "NOTHERE", "HOME.BIN", &f, &size));
    assert(fr_open(&fs, "OVERSEER", "HOME.BIN", &f, &size) && size == 10940U);
    uint32_t n = 0;
    while (fr_next(&fs, &f, buf)) {
        for (uint32_t k = 0; k < 512 && n + k < size; ++k) assert(buf[k] == byte_of(n + k));
        n += 512U;
    }
    assert(n == 11264U);
    /* A broken chain and a bad sector end the file early */
    link_to(20, 0);
    assert(fr_mount(&fs, rd) && fr_open(&fs, "OVERSEER", "HOME.BIN", &f, &size));
    for (n = 0; fr_next(&fs, &f, buf); ++n) {}
    assert(n == 12U);
    s_bad = at(401);
    assert(fr_open(&fs, "OVERSEER", "HOME.BIN", &f, &size));
    for (n = 0; fr_next(&fs, &f, buf); ++n) {}
    assert(n == 4U);
    /* A folder chain that goes in a circle must end */
    s_bad = 0xFFFFFFFFU;
    link_to(300, 5);
    memcpy(sec(at(300) + 1), "OTHER   ", 8);
    for (uint32_t s = 1; s < g.spc; ++s)
        for (uint32_t i = 0; i < 16; ++i) entry(sec(at(300) + s) + 32U * i, "OTHER   BIN", 0x20, 6, 1);
    assert(fr_mount(&fs, rd) && !fr_open(&fs, "OVERSEER", "HOME.BIN", &f, &size));
}

static void hash_is(const char *in, uint32_t times, const char *hex) {
    sha256_t s;
    uint8_t d[32];
    char got[65];
    sha256_init(&s);
    for (uint32_t i = 0; i < times; ++i) sha256_update(&s, (const uint8_t *)in, strlen(in));
    sha256_final(&s, d);
    for (int i = 0; i < 32; ++i) sprintf(got + 2 * i, "%02x", d[i]);
    assert(strcmp(got, hex) == 0);
}

int main(void) {
    static fr_fs_t fs;
    assert(!fr_mount(&fs, rd)); /* Empty card */
    check(true, 0);
    check(true, 8192);
    check(false, 0);
    check(false, 63);
    hash_is("", 0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    hash_is("abc", 1, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    hash_is("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 1,
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    hash_is("aaaaaaaaaa", 100000, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    puts("ALL LOADER TESTS PASSED!");
    return 0;
}
