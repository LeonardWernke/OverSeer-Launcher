#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RLP_CAT_LOGIC_MAX_ITEMS    20U
#define RLP_CAT_LOGIC_MAX_VERSIONS 10U

typedef struct {
    char fid[40];
    char name[40];
    char author[24];
} rlp_cat_l_item_t;

typedef struct {
    char     version[24];
    char     date[11];
    char     url[256];
    uint32_t file_size;
    uint32_t app_size;
    uint32_t data_size;
} rlp_cat_l_version_t;

typedef enum {
    RLP_CAT_MODE_LIST = 0,
    RLP_CAT_MODE_VERSIONS,
} rlp_cat_mode_t;

typedef enum {
    RLP_CAT_PARSE_OK = 0,
    RLP_CAT_PARSE_ERR,
} rlp_cat_parse_err_t;

typedef enum {
    RLP_CAT_VAL_NONE = 0,
    RLP_CAT_VAL_STR,
    RLP_CAT_VAL_NUM,
    RLP_CAT_VAL_LIT,
} rlp_cat_val_kind_t;

typedef struct {
    rlp_cat_mode_t      mode;
    rlp_cat_parse_err_t err;
    uint8_t             depth;
    uint8_t             in_arr_depth; /* Depth where items/versions array lives, 0 if outside */
    uint8_t             item_depth;   /* Depth of current object inside array */
    bool                expect_key;
    bool                in_str;
    bool                str_is_key;
    bool                esc;
    uint8_t             u_left;
    uint16_t            u_val;
    bool                in_num;
    bool                num_neg;
    bool                num_frac;
    uint32_t            num_val;
    bool                in_lit;
    uint8_t             lit_len;

    char                key[24];
    uint8_t             key_len;
    char                str[256];
    uint16_t            str_len;
    bool                str_trunc;

    /* List mode state */
    uint16_t            total;
    bool                have_total;
    uint16_t            seen_items;
    uint16_t            skip_items;
    rlp_cat_l_item_t   *items;
    size_t              item_cap;
    size_t              item_count;
    rlp_cat_l_item_t    cur_item;

    /* Versions mode state */
    rlp_cat_l_version_t *versions;
    size_t               ver_cap;
    size_t               ver_count;
    rlp_cat_l_version_t  cur_ver;
    uint32_t             cur_ss;
    uint32_t             cur_fs;
    uint32_t             cur_fs2;

    /* Track container types by depth (bit=1 object, bit=0 array) */
    uint16_t             obj_mask;
} rlp_cat_parser_t;

void rlp_cat_parser_init_list(rlp_cat_parser_t *p, rlp_cat_l_item_t *out,
                              size_t cap, uint16_t skip);
void rlp_cat_parser_init_versions(rlp_cat_parser_t *p, rlp_cat_l_version_t *out,
                                  size_t cap);
rlp_cat_parse_err_t rlp_cat_parser_feed(rlp_cat_parser_t *p, const uint8_t *data, size_t len);
rlp_cat_parse_err_t rlp_cat_parser_finish(rlp_cat_parser_t *p);

/* Short description from catalog/apps.json, or NULL for an app that is not described there. */
const char *rlp_cat_about(const char *fid);

/* Direct .bin URL from catalog/apps.json, or NULL if absent or unknown. */
const char *rlp_cat_direct_url(const char *fid);

/* Address of the project page without "https://", or NULL if unknown. */
const char *rlp_cat_project(const char *fid);

/* Lists Picks (entries with url or swap) from catalog/apps.json: url entries first, then by name.
 * query filters case-insensitively on name and about. Sets *total when non-NULL. */
size_t rlp_cat_picks(const char *query, rlp_cat_l_item_t *out, size_t skip, size_t max, uint16_t *total);

/* Fills *out with the single synthetic "latest" version for a fid with a direct url. */
bool rlp_cat_direct_version(const char *fid, rlp_cat_l_version_t *out);

/* Exact name lookup in catalog/apps.json. Returns NULL if unknown. */
const char *rlp_cat_fid_by_name(const char *name);

/* Replaces the first "from" in the last path segment of url with "to" (case-sensitive).
 * Returns true if changed; leaves url untouched on no match or if the result does not fit. */
bool rlp_cat_swap_board(const char *fid, char *url, size_t cap);

/* Both dates must look like YYYY-MM-DD, else false. */
bool rlp_cat_is_newer(const char *have_date, const char *new_date);

typedef enum {
    RLP_CAT_BOARD_UNKNOWN = 0,
    RLP_CAT_BOARD_THIS,   /* Built for the 2.4 inch 2432S024R */
    RLP_CAT_BOARD_OTHER,  /* Built for another board: same screen, but touch is wired differently */
} rlp_cat_board_t;

/* Projects put the board into the file name. The service itself does not tell it. */
rlp_cat_board_t rlp_cat_board_of(const char *url);

/* Encodes query values (unreserved A-Za-z0-9-_.~ kept; others %XX). Returns false if truncated. */
bool rlp_cat_url_encode(const char *in, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
