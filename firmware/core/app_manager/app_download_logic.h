#pragma once
/* The download list and the update check on the card: one line per entry, fields separated by tabs. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RLP_DLL_LINE_MAX 800U /* With the ending zero */
#define RLP_DLL_HEAD     "overseer-downloads 1"

typedef struct {
    char     url[256];
    char     name[64];
    char     fid[40];
    char     version[24];
    char     date[11];
    char     dst[128]; /* The finished file */
    char     etag[64]; /* Tells whether the server still has the same file. "" = not known */
    uint32_t total;    /* 0 = not known */
    bool     failed;
} rlp_dll_entry_t;

#define RLP_DLL_FILES_DIR "/sdcard/downloads" /* Everything that is not an app */
#define RLP_DLL_FILE_MAX  80U                 /* Longest file name there */

/* A plain name with an ending that boards of this kind use: fonts, pictures, sounds, scripts and so on.
 * The page has the same list (web_ui/page/search.js). */
bool   rlp_dll_file_ok(const char *name);
/* Tabs, line ends and other control characters become spaces. */
void   rlp_dll_clean(char *s);
/* Cuts `line` into fields in place, without the line end. Returns the number of fields. */
size_t rlp_dll_split(char *line, char **out, size_t max);
/* Line with its end, 0 if it does not fit. */
size_t rlp_dll_format(const rlp_dll_entry_t *e, char *out, size_t cap);
/* False for anything the launcher would not have written: the card is not trusted. */
bool   rlp_dll_parse(char *line, rlp_dll_entry_t *out);
/* First byte to ask for when `have` bytes are on the card. Whole blocks only: the end of a file is
 * not safe after a power cut. 0 = start again. */
uint32_t rlp_dll_resume_at(const rlp_dll_entry_t *e, uint32_t have);
