#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    RLP_VIEW_HOME = 0,
    RLP_VIEW_APPS,
    RLP_VIEW_APP_DETAIL,
    RLP_VIEW_GET_APPS,
    RLP_VIEW_GET_APP_DETAIL,
    RLP_VIEW_GET_APP_INFO,
    RLP_VIEW_APP_MANAGE,
    RLP_VIEW_FILES,
    RLP_VIEW_FILE_SHEET,
    RLP_VIEW_INSTALL,
    RLP_VIEW_DOWNLOADS,
    RLP_VIEW_SETTINGS,
    RLP_VIEW_WIFI,
    RLP_VIEW_WEB_ACCESS,
    RLP_VIEW_HOTSPOT,
    RLP_VIEW_PRIVACY,
    RLP_VIEW_DISPLAY,
    RLP_VIEW_STARTUP,
    RLP_VIEW_APP_SPACE,
    RLP_VIEW_DATA_SIZE,
    RLP_VIEW_UPDATE,
    RLP_VIEW_UPDATE_PROMPT,
    RLP_VIEW_UPDATE_NO_KEY,
    RLP_VIEW_RELEASE_NOTES,
    RLP_VIEW_RELEASES,
    RLP_VIEW_GROUP,    /* One page of the settings, see k_rows in ui_cfg.c */
    RLP_VIEW_LOGS,
    RLP_VIEW_SYS_INFO,
    RLP_VIEW_PIN,
    RLP_VIEW_REPO,
    RLP_VIEW_FLASH_LAYOUT,
    RLP_VIEW_CFG_BACKUP,
    RLP_VIEW_RECOVERY,
    RLP_VIEW_CLOCK,
    RLP_VIEW_DESTRUCT,
    RLP_VIEW_VAULT,
    RLP_VIEW_CRASH,
    RLP_VIEW_PEER,
    RLP_VIEW_SELFTEST,
    RLP_VIEW_APP_OPTIONS,
    RLP_VIEW_FIND,
    RLP_VIEW_USB,
} rlp_view_t;

void rlp_app_ui_show_home(void);
void rlp_app_ui_show_recovery(const char *reason);
void rlp_app_ui_show_setup(void);      /* What a new owner needs */
void rlp_app_ui_show_start_menu(void); /* OverSeer, the app or Recovery */
void rlp_app_ui_show_move_home(uint8_t pct, const char *msg);
void rlp_app_ui_show_wiping(const char *msg);
void rlp_app_ui_show_wipe_error(const char *msg);
void rlp_app_ui_request_refresh(void);
void rlp_app_ui_request_display_sync(void);
void rlp_app_ui_tick(void);
bool ui_peer_viewing(void); /* The display shows another board (ui_peer.c) */
void ui_peer_draw(void);    /* As often as possible */
