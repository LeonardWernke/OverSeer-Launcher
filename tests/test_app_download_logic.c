#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "app_manager/app_download_logic.h"

static rlp_dll_entry_t sample(void) {
    rlp_dll_entry_t e;
    memset(&e, 0, sizeof(e));
    strcpy(e.url, "https://example.com/a.bin?x=1");
    strcpy(e.name, "My app");
    strcpy(e.fid, "CFW1");
    strcpy(e.version, "v1.2");
    strcpy(e.date, "2026-10-01");
    strcpy(e.dst, "/sdcard/firmware/My app.bin");
    strcpy(e.etag, "\"0x8DC\"");
    e.total = 1063904U;
    return e;
}

static bool parses(const char *line) {
    char b[RLP_DLL_LINE_MAX * 2U];
    rlp_dll_entry_t e;
    strcpy(b, line);
    return rlp_dll_parse(b, &e);
}

int main(void) {
    char line[RLP_DLL_LINE_MAX];
    rlp_dll_entry_t e = sample(), r;

    /* There and back, also with empty fields */
    assert(rlp_dll_format(&e, line, sizeof(line)) == strlen(line));
    assert(rlp_dll_parse(line, &r) && memcmp(&e, &r, sizeof(e)) == 0);
    e.fid[0] = e.version[0] = e.date[0] = e.etag[0] = '\0';
    memset(e.fid, 0, sizeof(e.fid)); memset(e.version, 0, sizeof(e.version));
    memset(e.date, 0, sizeof(e.date)); memset(e.etag, 0, sizeof(e.etag));
    e.total = 0U;
    e.failed = true;
    assert(rlp_dll_format(&e, line, sizeof(line)) > 0U);
    assert(rlp_dll_parse(line, &r) && memcmp(&e, &r, sizeof(e)) == 0);

    /* The longest entry fits into a line */
    e = sample();
    memset(e.url + 8, 'u', 247); e.url[255] = '\0';
    memset(e.name, 'n', 63); memset(e.fid, 'f', 39); memset(e.version, 'v', 23); memset(e.etag, 'e', 63);
    memset(e.dst + 17, 'd', 106); strcpy(e.dst + 123, ".bin");
    e.total = UINT32_MAX;
    assert(rlp_dll_format(&e, line, sizeof(line)) > 0U && rlp_dll_parse(line, &r));
    assert(rlp_dll_format(&e, line, 100) == 0U);

    /* Other files: only known types and plain names */
    assert(rlp_dll_file_ok("tv.ir") && rlp_dll_file_ok("Font 20.VLW") && rlp_dll_file_ok("a.b.json"));
    assert(!rlp_dll_file_ok("a.exe") && !rlp_dll_file_ok("a") && !rlp_dll_file_ok(".json") && !rlp_dll_file_ok("a."));
    assert(!rlp_dll_file_ok("../a.json") && !rlp_dll_file_ok("x/a.json") && !rlp_dll_file_ok("a.json\n"));
    assert(!rlp_dll_file_ok("a.jso") && !rlp_dll_file_ok("a.json txt") && !rlp_dll_file_ok("a.littlefslittlefs"));
    assert(parses("https://a/b\tn\t\t\t\t/sdcard/downloads/a.ir\t\t5\t0\n"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/downloads/a.exe\t\t5\t0\n"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/downloads/../a.ir\t\t5\t0\n"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/downloads/x/a.ir\t\t5\t0\n"));

    /* Nothing foreign from the card */
    assert(parses("https://a/b\tn\t\t\t\t/sdcard/firmware/a.bin\t\t5\t0\n"));
    assert(parses("https://a/b\tn\t\t\t\t/sdcard/firmware/a.bin\t\t5\t0\r\n"));
    assert(!parses("http://a/b\tn\t\t\t\t/sdcard/firmware/a.bin\t\t5\t0"));
    assert(!parses("https://a/b\t\t\t\t\t/sdcard/firmware/a.bin\t\t5\t0"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/overseer/a.bin\t\t5\t0"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/firmware/../a.bin\t\t5\t0"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/firmware/x/a.bin\t\t5\t0"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/firmware/.bin\t\t5\t0"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/firmware/a.txt\t\t5\t0"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/firmware/a.bin\t\t\t0"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/firmware/a.bin\t\t-1\t0"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/firmware/a.bin\t\t5x\t0"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/firmware/a.bin\t\t5\t2"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/firmware/a.bin\t\t5"));
    assert(!parses("https://a/b\tn\t\t\t\t/sdcard/firmware/a.bin\t\t5\t0\t1"));
    assert(!parses("https://a/b\tn\x01\t\t\t\t/sdcard/firmware/a.bin\t\t5\t0"));
    assert(!parses(""));

    char s[] = "a\tb\nc\x7f";
    rlp_dll_clean(s);
    assert(strcmp(s, "a b c ") == 0);
    e = sample();
    e.name[2] = '\t';
    assert(rlp_dll_format(&e, line, sizeof(line)) == 0U);

    /* Where to go on */
    e = sample();
    assert(rlp_dll_resume_at(&e, 0U) == 0U);
    assert(rlp_dll_resume_at(&e, 4095U) == 0U);
    assert(rlp_dll_resume_at(&e, 10000U) == 8192U);
    assert(rlp_dll_resume_at(&e, e.total) == (e.total & ~4095U));
    assert(rlp_dll_resume_at(&e, e.total + 1U) == 0U);
    e.total = 8192U;
    assert(rlp_dll_resume_at(&e, 8192U) == 0U);
    e = sample();
    e.etag[0] = '\0';
    assert(rlp_dll_resume_at(&e, 10000U) == 0U);

    printf("ALL APP DOWNLOAD LOGIC TESTS PASSED!\n");
    return 0;
}
