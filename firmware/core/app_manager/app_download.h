#pragma once
/* Downloads to /firmware on the SD card, in the background. The list and half files outlive a restart.
 * Boards with enough free memory run
 * RLP_DL_PARALLEL at a time, the others one after the other (http_stream.c). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_manager/app_install.h"
#include "app_manager/sd_files_logic.h"
#include "esp_err.h"

#define RLP_DL_MAX      8U /* Entries in the list */
#define RLP_DL_PARALLEL 2U
#define RLP_FW_DIR      "/sdcard/firmware"
#define RLP_FW_PATH_MAX 128U

typedef enum { RLP_DL_WAITING = 0, RLP_DL_RUNNING, RLP_DL_DONE, RLP_DL_FAILED } rlp_dl_state_t;

typedef struct {
    uint16_t       id;
    rlp_dl_state_t state;
    uint8_t        pct;
    uint32_t       done_kb;
    uint32_t       total_kb; /* 0 = unknown */
    char           name[RLP_INST_NAME_MAX + 1U];
    char           msg[48];
} rlp_dl_item_t;

/* At the start, before any job. Deletes half files that belong to no entry. */
void      rlp_dl_init(void);
/* NOT_FOUND: no card. INVALID_STATE: this app is on its way already. NO_MEM: the list is full. */
esp_err_t rlp_dl_add(const char *url, const char *name, const rlp_inst_origin_t *from);
/* The same, but it replaces `file` in /firmware. */
esp_err_t rlp_dl_add_file(const char *url, const char *name, const rlp_inst_origin_t *from, const char *file);
/* Any other file, to /downloads. INVALID_ARG also: this type is not allowed (rlp_dll_file_ok). */
esp_err_t rlp_dl_add_other(const char *url, const char *file);
size_t    rlp_dl_list(rlp_dl_item_t *out, size_t max); /* Oldest first */
void      rlp_dl_cancel(uint16_t id);                  /* Or takes a finished one off the list */
esp_err_t rlp_dl_retry(uint16_t id);
void      rlp_dl_clear_ended(void);
void      rlp_dl_cancel_all(void); /* Returns when nothing writes to the card any more, or after 11 s */
/* Stops the running ones and frees their memory. They go on when no flash or card job is active, so
 * claim that first (rlp_update_claim_op). Takes about 0.2 s, 11 s if the network hangs. */
void      rlp_dl_suspend(void);
/* `failed` counts the ones the user has not seen. Any pointer may be NULL. */
void      rlp_dl_counts(uint8_t *active, uint8_t *failed, uint8_t *pct);
void      rlp_dl_mark_seen(void);
bool      rlp_dl_busy(void);
uint8_t   rlp_dl_running(void);
/* From the web page: the start waits 10 s after the last one, to leave time to add more. */
void      rlp_dl_hold(void);
/* True: the web server has to stop until the list is done. Not on boards with much memory. */
bool      rlp_dl_needs_web_memory(void);
bool      rlp_dl_take_event(char *msg, size_t cap); /* Once for each finished or failed download */
void      rlp_dl_tick(void);                        /* Starts waiting ones. Call it about every second. */

/* ---- files in /firmware, shared with the installer ---- */
/* A file of this name may belong to another app: then the new one gets a number. The list tells its
 * apps apart (fid). For other sources the name decides, as in any copy of a file. */
void rlp_fw_pick_path(const char *name, const char *fid, char out[RLP_FW_PATH_MAX]);
bool rlp_fw_has_room(uint32_t need);
bool rlp_fw_rename_over(const char *tmp, const char *dst);
bool rlp_fw_load_src(const char *bin_path, rlp_fml_src_t *out);
/* `app_id` may be NULL: not known yet. */
void rlp_fw_write_src(const char *bin_path, const char *name, const rlp_inst_origin_t *org, const char *app_id);
