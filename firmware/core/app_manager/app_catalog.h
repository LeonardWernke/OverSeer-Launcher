#pragma once
/* Online app list (api.launcherhub.net, the same source Launcher uses). Runs in its own task. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_manager/app_catalog_logic.h"
#include "board.h"
#include "esp_err.h"

#define RLP_CAT_PAGE_ITEMS    20U
#define RLP_CAT_MAX_VERSIONS  10U

typedef struct { char fid[40]; char name[40]; char author[24]; } rlp_cat_item_t;

typedef struct {
    char     version[24];
    char     date[11];
    char     url[256];
    uint32_t file_size;
    uint32_t app_size;  /* 0 = unknown */
    uint32_t data_size;
} rlp_cat_version_t;

typedef enum { RLP_CAT_IDLE = 0, RLP_CAT_LOADING, RLP_CAT_READY, RLP_CAT_FAILED } rlp_cat_state_t;
typedef enum {
#if RLP_HAS_APP_FIX
    RLP_CAT_PICKS = 0,
    RLP_CAT_BY_DOWNLOADS,
#else
    RLP_CAT_BY_DOWNLOADS = 0,
#endif
    RLP_CAT_BY_NAME,
    RLP_CAT_BY_DATE
} rlp_cat_order_t;

/* Results stay in heap until rlp_cat_release(). Call release when the screen closes. */
esp_err_t       rlp_cat_load_list(const char *query, rlp_cat_order_t order, uint8_t page); /* page from 1 */
esp_err_t       rlp_cat_load_versions(const char *fid);
/* Waits for the answer and leaves the results above alone. */
esp_err_t       rlp_cat_fetch_versions(const char *fid, rlp_cat_l_version_t *out, size_t max, size_t *count,
                                       bool (*should_stop)(void *));
rlp_cat_state_t rlp_cat_state(char *msg, size_t cap);
size_t          rlp_cat_items(rlp_cat_item_t *out, size_t first, size_t max, uint16_t *total);
size_t          rlp_cat_versions(rlp_cat_version_t *out, size_t first, size_t max);
void            rlp_cat_release(void);
