#pragma once
/* Projects on GitHub and their files, for the page "Find files" (ui/ui_find.c). One request at a time. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "github_manager/find_logic.h"

typedef enum { RLP_FIND_IDLE = 0, RLP_FIND_BUSY, RLP_FIND_READY, RLP_FIND_FAILED } rlp_find_state_t;

/* page: from 1. INVALID_STATE: no network. */
esp_err_t rlp_find_projects(const char *words, rlp_find_kind_t kind, uint8_t page);
/* Files of the last releases, then of the project itself. first: so many are left out. */
esp_err_t rlp_find_files(const char *repo, rlp_find_kind_t kind, uint16_t first);
rlp_find_state_t rlp_find_state(char *msg, size_t cap);
/* Of the last answer. more: another page exists. */
uint16_t  rlp_find_count(bool *more);
bool      rlp_find_get_project(uint16_t i, rlp_find_repo_t *out);
bool      rlp_find_get_file(uint16_t i, rlp_find_file_t *out);
/* Ends a running request and frees the lists. */
void      rlp_find_release(void);
/* Puts it on the download list. https only. Errors as rlp_dl_add(); INVALID_SIZE: the address is too long. */
esp_err_t rlp_find_save(const char *url);
/* All files of a project in one archive. */
esp_err_t rlp_find_save_project(const char *repo);
