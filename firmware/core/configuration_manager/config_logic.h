#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RLP_CFG_MAGIC_V1   0x524C5031U /* "RLP1" */
#define RLP_CFG_MAGIC_V2   0x524C5032U /* "RLP2" */
#define RLP_CFG_MAGIC_V3   0x524C5033U /* "RLP3" */
#define RLP_CFG_MAGIC_V4   0x524C5034U /* "RLP4" */
#define RLP_MAX_SAVED_NETS 4

#define RLP_DEFAULT_THEME_BG      0x05080DU
#define RLP_DEFAULT_THEME_SURFACE 0x0E1621U
#define RLP_DEFAULT_THEME_ACCENT  0x22D3EEU
#define RLP_DEFAULT_THEME_TEXT    0xF8FAFCU

typedef struct {
    char ssid[33];
    char password[65];
} rlp_wifi_cred_t;

/* Legacy v1 layout preserved for automatic migration */
typedef struct {
    uint32_t magic;
    uint16_t schema_ver;
    uint16_t reserved;
    char     device_name[24];
    uint8_t  brightness;
    uint8_t  rotation;
    uint8_t  auto_dim;
    uint8_t  log_level;
    uint8_t  touch_cal_valid;
    uint16_t touch_cal[4];
    uint32_t crc32;
} rlp_config_v1_t;

/* Legacy v2 layout preserved for automatic migration */
typedef struct {
    uint32_t        magic;
    uint16_t        schema_ver;
    uint16_t        reserved;
    char            device_name[24];
    uint8_t         brightness;
    uint8_t         rotation;
    uint8_t         sleep_timeout_s;
    uint8_t         auto_dim;
    uint8_t         log_level;
    uint8_t         touch_cal_valid;
    uint8_t         touch_invert_x;
    uint8_t         touch_invert_y;
    uint8_t         touch_swap_xy;
    uint16_t        touch_cal[4];
    char            repo_owner[32];
    char            repo_name[48];
    char            repo_branch[24];
    char            release_channel[12];
    uint8_t         auto_check_updates;
    uint16_t        check_interval_min;
    char            declined_version[32];
    uint8_t         saved_net_count;
    rlp_wifi_cred_t saved_nets[RLP_MAX_SAVED_NETS];
    uint32_t        crc32;
} rlp_config_v2_t;

/* Legacy v3 layout preserved for automatic migration */
typedef struct {
    uint32_t        magic;
    uint16_t        schema_ver;
    uint16_t        reserved;
    char            device_name[24];
    uint8_t         brightness;
    uint8_t         rotation;
    uint8_t         sleep_timeout_s;
    uint8_t         auto_dim;
    uint8_t         log_level;
    uint8_t         touch_cal_valid;
    uint8_t         touch_invert_x;
    uint8_t         touch_invert_y;
    uint8_t         touch_swap_xy;
    uint16_t        touch_cal[4];
    char            repo_owner[32];
    char            repo_name[48];
    char            repo_branch[24];
    char            release_channel[12];
    uint8_t         auto_check_updates;
    uint16_t        check_interval_min;
    char            declined_version[32];
    uint8_t         saved_net_count;
    rlp_wifi_cred_t saved_nets[RLP_MAX_SAVED_NETS];
    uint32_t        theme_bg;
    uint32_t        theme_surface;
    uint32_t        theme_accent;
    uint32_t        theme_text;
    uint32_t        crc32;
} rlp_config_v3_t;

/* Current v4 layout (adds Accessible Big-Button UI mode & Web UI toggle) */
typedef struct {
    uint32_t        magic;
    uint16_t        schema_ver;
    uint16_t        reserved;
    char            device_name[24];
    /* Display & Touch */
    uint8_t         brightness;       /* 25..255 */
    uint8_t         rotation;         /* 1 or 3 (landscape) */
    uint8_t         sleep_timeout_s;  /* 0=never, else seconds */
    uint8_t         auto_dim;         /* 0/1 */
    uint8_t         log_level;        /* 0=INFO,1=WARN,2=ERR */
    uint8_t         touch_cal_valid;  /* 0/1 */
    uint8_t         touch_invert_x;   /* 0/1 */
    uint8_t         touch_invert_y;   /* 0/1 */
    uint8_t         touch_swap_xy;    /* 0/1 */
    uint16_t        touch_cal[4];     /* x_min, x_max, y_min, y_max */
    /* GitHub Repository & Updates */
    char            repo_owner[32];
    char            repo_name[48];
    char            repo_branch[24];
    char            release_channel[12]; /* stable | beta | dev */
    uint8_t         auto_check_updates;  /* 0/1 */
    uint16_t        check_interval_min;  /* 5..1440 */
    char            declined_version[32];
    /* Saved Wi-Fi networks (no PAT stored here — PAT uses isolated rlp_sec NVS!) */
    uint8_t         saved_net_count;
    rlp_wifi_cred_t saved_nets[RLP_MAX_SAVED_NETS];
    /* Custom UI Theme (0x00RRGGBB) */
    uint32_t        theme_bg;
    uint32_t        theme_surface;
    uint32_t        theme_accent;
    uint32_t        theme_text;
    /* Accessibility & Web UI */
    uint8_t         ui_big_mode;      /* 0=standard, 1=big buttons / finger mode */
    uint8_t         web_ui_enabled;   /* 0=off, 1=HTTP UI enabled when Wi-Fi connected */
    uint32_t        crc32;
} rlp_config_t;

uint32_t rlp_crc32_compute(const void *data, size_t len);
void rlp_cfg_set_defaults(rlp_config_t *cfg);
void rlp_cfg_reset_keep_touch(rlp_config_t *cfg);
void rlp_cfg_seal(rlp_config_t *cfg);
bool rlp_cfg_validate(const rlp_config_t *cfg);
bool rlp_cfg_touch_cal_usable(const rlp_config_t *cfg);
bool rlp_cfg_sanitize(rlp_config_t *cfg);
bool rlp_cfg_migrate_v1(const rlp_config_v1_t *old_cfg, rlp_config_t *out_cfg);
bool rlp_cfg_migrate_v2(const rlp_config_v2_t *old_cfg, rlp_config_t *out_cfg);
bool rlp_cfg_migrate_v3(const rlp_config_v3_t *old_cfg, rlp_config_t *out_cfg);
bool rlp_cfg_upsert_wifi(rlp_config_t *cfg, const char *ssid, const char *pass);
bool rlp_cfg_remove_wifi(rlp_config_t *cfg, const char *ssid);
