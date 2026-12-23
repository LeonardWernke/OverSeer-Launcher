#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define RLP_GH_MAX_RELEASES 6

typedef struct {
    char     tag[32];
    char     name[40];
    char     notes[220];
    char     asset_name[48];
    char     asset_url[220];
    uint32_t asset_size;
    char     manifest_url[220];
    char     sig_name[64];
    char     sig_url[220];
    bool     prerelease;
} rlp_gh_release_t;

typedef struct {
    bool     repo_reachable;
    bool     update_available;
    bool     prompt_pending;
    bool     downloading;
    bool     busy;
    uint8_t  download_pct;
    int      last_http_status;
    int      rate_limit_remaining;
    uint32_t rate_limit_reset;
    char     default_branch[24];
    char     status_msg[64];
    char     available_tag[32];
    char     last_manifest_status[32];
    char     last_sig_status[32];
    size_t   release_count;
} rlp_gh_status_t;

void rlp_gh_init(void);
void rlp_gh_start_auto_checker(void);
void rlp_gh_get_status(rlp_gh_status_t *out);
size_t    rlp_gh_release_count(void);
bool      rlp_gh_get_release(size_t idx, rlp_gh_release_t *out);
bool rlp_gh_get_pending_release(rlp_gh_release_t *out);

esp_err_t rlp_gh_test_connection(void);
esp_err_t rlp_gh_fetch_releases(void);
esp_err_t rlp_gh_check_for_updates(bool manual);
bool      rlp_gh_trigger_async(int op); /* 1=test, 2=releases, 3=check_updates */

/* User decisions for update prompt — NEVER called automatically! */
void rlp_gh_remind_later(void);
void rlp_gh_decline_update(void);
/* no_key_ok: install even when there is no trusted key to check the signature. Only after the user agreed
 * at the board. Without it, ESP_ERR_NOT_ALLOWED. It changes nothing while a key is set. */
esp_err_t rlp_gh_start_download_install(const rlp_gh_release_t *rel, bool no_key_ok);
void rlp_gh_cancel_download(void);
