#pragma once
/* Finding files in GitHub projects: reads the answers of GitHub while they come in, because one can have
 * megabytes. Without hardware, tested on the PC (tests/test_find_logic.c). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RLP_FIND_REPOS 12U /* On one page of a search */
#define RLP_FIND_FILES 40U
#define RLP_FIND_URL   256U

typedef enum {
    RLP_FIND_ALL = 0, /* All of them, without source code and texts */
    RLP_FIND_APP, RLP_FIND_PAGE, RLP_FIND_RADIO, RLP_FIND_LOOK, RLP_FIND_SOUND, RLP_FIND_SCRIPT, RLP_FIND_TEXT,
    RLP_FIND_PACK,
    RLP_FIND_KINDS,
} rlp_find_kind_t;

typedef struct {
    char     name[80]; /* owner/project */
    char     about[64];
    uint32_t stars;
} rlp_find_repo_t;

typedef struct {
    char     path[128]; /* Of a release: tag/file */
    uint32_t size;
    bool     release;
} rlp_find_file_t;

typedef enum { RLP_FIND_READ_REPOS = 0, RLP_FIND_READ_RELEASES, RLP_FIND_READ_TREE } rlp_find_what_t;

typedef struct {
    rlp_find_what_t  what;
    rlp_find_kind_t  kind;
    const char      *repo;  /* For files */
    rlp_find_repo_t *repos;
    rlp_find_file_t *files;
    uint16_t         count, max, skip;
    bool             more;  /* There are others behind the last one */
    bool             bad;   /* This is no JSON */

    /* The rest is for the reader. */
    uint8_t  depth, u_left;
    uint32_t objects;       /* One bit for each level: object or list */
    bool     in_str, esc, want_key, is_key, cut, blob;
    char     key[20], text[128], tag[40];
    uint8_t  key_len, text_len;
    uint32_t number;
    bool     in_number;
    union { rlp_find_repo_t repo; rlp_find_file_t file; } now;
} rlp_find_reader_t;

void rlp_find_start(rlp_find_reader_t *r, rlp_find_what_t what, rlp_find_kind_t kind);
/* False: broken, or nothing more is needed (more). */
bool rlp_find_feed(rlp_find_reader_t *r, const uint8_t *data, size_t len);

/* Kind of a file by the end of its name. False: not one for the card. */
bool rlp_find_fits(const char *path, rlp_find_kind_t kind);
const char *rlp_find_kind_name(rlp_find_kind_t kind);

/* "owner/project", also as an address: https://github.com/owner/project/tree/main */
bool rlp_find_is_project(const char *typed, char *out, size_t cap);
/* False: too long. */
bool rlp_find_search_url(const char *words, rlp_find_kind_t kind, uint8_t page, char *out, size_t cap);
bool rlp_find_file_url(const char *repo, const rlp_find_file_t *f, char *out, size_t cap);
/* A name for the card from a path or an address. False: no such file is allowed there (rlp_dll_file_ok). */
bool rlp_find_card_name(const char *path, char *out, size_t cap);
