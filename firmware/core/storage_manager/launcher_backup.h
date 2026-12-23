#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "storage_manager/launcher_backup_logic.h"

typedef struct {
    char     name[RLP_BKP_NAME_MAX + 1U];
    char     version[32];
    uint32_t build_num;
    uint32_t size_bytes;
    uint8_t  sha256[RLP_BKP_SHA256_LEN];
} rlp_bkp_entry_t;

typedef struct {
    bool      backing_up;
    bool      restoring;
    uint8_t   pct;
    char      name[RLP_BKP_NAME_MAX + 1U];
    char      msg[80];
    esp_err_t last_err;
} rlp_bkp_status_t;

void rlp_launcher_bkp_init(void);
void rlp_launcher_bkp_start_auto(void);
/* When nothing else runs: starts a stopped background backup again. */
void rlp_launcher_bkp_resume(void);
void rlp_launcher_bkp_cancel(void);
/* Stop a background backup and wait for it. False while a restore runs or it does not stop. */
bool rlp_launcher_bkp_yield(void);
bool rlp_launcher_bkp_wait_idle(uint32_t timeout_ms);

size_t rlp_launcher_bkp_list(rlp_bkp_entry_t *out, size_t max_out);
bool   rlp_launcher_bkp_has_any(void);
bool   rlp_launcher_bkp_get_latest(rlp_bkp_entry_t *out);

esp_err_t rlp_launcher_bkp_start_restore(const char *filename);
esp_err_t rlp_launcher_bkp_start_restore_latest(void);

void rlp_launcher_bkp_get_status(rlp_bkp_status_t *out);
bool rlp_launcher_bkp_is_busy(void);
bool rlp_launcher_bkp_is_restoring(void);
