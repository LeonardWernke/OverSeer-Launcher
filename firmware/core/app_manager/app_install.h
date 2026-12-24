#pragma once
/* One installer for every source: SD file, web address, browser upload. One job at a time. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define RLP_INST_NAME_MAX 63U
#define RLP_INST_URL_MAX  255U

#define RLP_INST_F_START    0x01U /* Start the app when it is installed */
#define RLP_INST_F_NO_DATA  0x02U /* Skip data files: more room for the app */
#define RLP_INST_F_SAVE_SD  0x04U /* Web address only: keep the file in /firmware instead of installing */

typedef enum { RLP_INST_SRC_SD = 0, RLP_INST_SRC_URL, RLP_INST_SRC_UPLOAD } rlp_inst_src_t;

typedef struct {
    bool           busy;
    bool           done_ok;   /* The last job finished well */
    rlp_inst_src_t src;
    uint8_t        flags;
    uint8_t        pct;
    uint32_t       done_kb;
    uint32_t       total_kb;  /* 0 = unknown */
    char           name[RLP_INST_NAME_MAX + 1U];
    char           msg[80];   /* Plain words: what happened and what to do */
    esp_err_t      last_err;
} rlp_inst_status_t;

void      rlp_inst_init(void);
esp_err_t rlp_inst_start_sd(const char *path, uint8_t flags); /* Full path below /sdcard */
esp_err_t rlp_inst_start_url(const char *url, const char *name, uint8_t flags); /* https:// only */

/* Where an app of the online list came from. Kept with the installed app for update checks. */
typedef struct {
    char fid[40];
    char version[24];
    char date[11];    /* YYYY-MM-DD */
} rlp_inst_origin_t;
/* Like rlp_inst_start_url(). `from` may be NULL. */
esp_err_t rlp_inst_start_listed(const char *url, const char *name, uint8_t flags,
                                const rlp_inst_origin_t *from);
/* What the installer found in the app, and what it blocked. 0 also for a signed app: not looked at. */
#define RLP_INST_RADIO_WIFI    1U
#define RLP_INST_RADIO_BT      2U
#define RLP_INST_RADIO_NO_WIFI 4U
#define RLP_INST_RADIO_NO_BT   8U
uint8_t rlp_inst_app_radio(void);
/* False: no app installed, or it did not come from the list. */
bool      rlp_inst_app_origin(rlp_inst_origin_t *out);
void      rlp_inst_cancel(void);
bool      rlp_inst_is_busy(void);
void      rlp_inst_get_status(rlp_inst_status_t *out);

/* Browser upload straight into flash; the web server task pushes the bytes. */
esp_err_t rlp_inst_push_begin(const char *name, uint32_t total, uint8_t flags);
esp_err_t rlp_inst_push(const void *data, size_t len);
esp_err_t rlp_inst_push_end(bool complete); /* RLP_INST_F_START is up to the caller */

/* Name of the installed app as the user knows it. False: no app installed. */
bool      rlp_inst_app_name(char *out, size_t cap);
/* Was the installed app installed with the app monitor? */
bool      rlp_inst_app_has_monitor(void);
esp_err_t rlp_inst_remove_app(void);
/* Copy the installed app's data to the SD card. ESP_ERR_NOT_FOUND: nothing to save. */
esp_err_t rlp_inst_save_old_data(void);
/* A launcher update needs the space of the app. Call the first one before it writes: it looks for the
 * app's file on the card, writes one if there is none, and remembers it. Without a card it does nothing.
 * The second one, called now and then by the UI task, installs that file again when the update is over,
 * also when it failed. It tries only once. */
esp_err_t rlp_inst_keep_app(void);
void      rlp_inst_bring_back(void);
