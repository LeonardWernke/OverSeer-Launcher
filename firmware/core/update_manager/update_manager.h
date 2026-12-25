#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "update_manager/version_logic.h"

typedef enum {
    RLP_FLASH_OP_NONE = 0,
    RLP_FLASH_OP_GH_OTA,
    RLP_FLASH_OP_SD_INSTALL,
    RLP_FLASH_OP_WIPE,
    RLP_FLASH_OP_SWITCH,
    RLP_FLASH_OP_SD_CARD,   /* Upload to the card or remount: the slot is not touched */
    RLP_FLASH_OP_MOVE_HOME, /* Home layout: copying verified launcher from ota_1 to ota_0 */
} rlp_flash_op_t;

typedef void (*rlp_move_home_progress_cb_t)(uint8_t pct, const char *msg);

typedef struct {
    char     active_slot[17];
    char     active_name[32];
    char     alt_slot[17];
    char     alt_name[32];
    uint32_t active_size_bytes;
    uint32_t active_used_bytes;
    uint8_t  active_used_pct;
    uint8_t  active_warn_pct;
    uint32_t alt_size_bytes;
    uint32_t alt_used_bytes;
    uint32_t max_launcher_bytes;
    uint32_t max_app_bytes;
    uint32_t move_home_attempts;
    bool     home_layout;
    bool     running_in_ota1;
    bool     move_home_needed;
    bool     partition_table_ok;
    bool     running_img_valid;
    bool     pending_verify;
    bool     alt_img_valid;
    char     alt_version[32];
    bool     return_supported;
    bool     crash_guard;  /* The bootloader stops an app that keeps crashing */
    bool     reset_mode_ok;    /* The bootloader knows the RESET setting */
    bool     app_crashed;  /* It did so just now */
    uint8_t  load_err;     /* A large app was not started: ldr_err_t */
    bool     cold_start;   /* After RESET or power-on, also when the loader ran in between */
} rlp_ota_status_t;

esp_err_t rlp_update_init(void);
bool rlp_update_is_launcher_name(const char *name);
const rlp_fw_meta_t *rlp_update_get_meta(void);
const char *rlp_build_commit(void); /* Of the source it was built from, "+" behind it: with changes */
const rlp_ota_status_t *rlp_update_get_status(void);
void rlp_update_mark_healthy(void);
esp_err_t rlp_update_move_home(rlp_move_home_progress_cb_t cb);
/* Allow new attempts and restart. Returns only on failure. */
esp_err_t rlp_update_retry_move_home(void);
esp_err_t rlp_update_get_running_sha256(uint8_t out_sha256[32], uint32_t *out_len);
esp_err_t rlp_update_rollback_and_reboot(void);
esp_err_t rlp_update_start_other_slot(void);
/* A large app is written past the staging functions. The mark for an unchecked slot stays until
 * the second call. */
esp_err_t rlp_update_stage_go_wide(void);
esp_err_t rlp_update_stage_finish_wide(void);
void rlp_update_record_history(const char *line);

/* What RESET and power-on do while an app is installed and running. Needs bootloader version 5. */
typedef enum {
    RLP_RESET_HOME = 0, /* Back to the launcher (default) */
    RLP_RESET_STAY = 1, /* Stay in the app. BOOT within 2 seconds after RESET leads to the launcher */
} rlp_reset_mode_t;
bool             rlp_update_reset_mode_supported(void);
rlp_reset_mode_t rlp_update_get_reset_mode(void);
esp_err_t        rlp_update_set_reset_mode(rlp_reset_mode_t mode);

/* Kept outside NVS: a wipe that loses power goes on at the next start.
 * The values are 1 + a sum of these choices. */
#define RLP_WIPE_DECOY   1U
#define RLP_WIPE_CARD    2U /* The whole SD card, too */
#define RLP_WIPE_DISABLE 4U /* Then the launcher itself */
#define RLP_WIPE_MARK(choices)   ((rlp_wipe_mark_t)(1U + (choices)))
#define RLP_WIPE_MARK_HAS(m, c)  ((m) != RLP_WIPE_MARK_NONE && ((((unsigned)(m)) - 1U) & (c)) != 0U)
typedef enum { RLP_WIPE_MARK_NONE = 0, RLP_WIPE_MARK_FIRST = 1, RLP_WIPE_MARK_LAST = 8 } rlp_wipe_mark_t;
rlp_wipe_mark_t rlp_update_get_wipe_mark(void);
esp_err_t       rlp_update_set_wipe_mark(rlp_wipe_mark_t mark);

/* Atomic mutual exclusion between everything that writes a slot, wipes, or changes the SD card. */
bool           rlp_update_claim_op(rlp_flash_op_t op);
void           rlp_update_release_op(rlp_flash_op_t op);
rlp_flash_op_t rlp_update_get_active_op(void);

/* Non-destructive OTA staging API (always writes to inactive slot; never touches running slot) */
esp_err_t rlp_update_stage_begin(uint32_t expected_size);
esp_err_t rlp_update_stage_write(const void *data, uint32_t len);
esp_err_t rlp_update_stage_read(uint32_t offset, void *buf, uint32_t len);
esp_err_t rlp_update_stage_commit(const rlp_fw_meta_t *candidate_meta);
esp_err_t rlp_update_stage_finish_no_switch(void);
esp_err_t rlp_update_invalidate_alt_slot(void);
void      rlp_update_stage_abort(void);
