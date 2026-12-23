#include "configuration_manager/config_logic.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "rlp_brand.h"
#include "rlp_version.h"

uint32_t rlp_crc32_compute(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; ++i) {
        crc ^= p[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = -(int32_t)(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

void rlp_cfg_set_defaults(rlp_config_t *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->magic = RLP_CFG_MAGIC_V4;
    cfg->schema_ver = RLP_CONFIG_SCHEMA_VER;
    snprintf(cfg->device_name, sizeof(cfg->device_name), "%s", RLP_BRAND_NAME);
    cfg->brightness = 210;
    cfg->rotation = 1;
    cfg->sleep_timeout_s = 0;
    cfg->auto_dim = 0;
    cfg->log_level = 0;
    cfg->touch_cal_valid = 0;
    cfg->touch_cal[0] = 300;
    cfg->touch_cal[1] = 3900;
    cfg->touch_cal[2] = 300;
    cfg->touch_cal[3] = 3900;
    snprintf(cfg->repo_owner, sizeof(cfg->repo_owner), "%s", RLP_DEFAULT_REPO_OWNER);
    snprintf(cfg->repo_name, sizeof(cfg->repo_name), "%s", RLP_DEFAULT_REPO_NAME);
    snprintf(cfg->repo_branch, sizeof(cfg->repo_branch), "%s", RLP_DEFAULT_REPO_BRANCH);
    snprintf(cfg->release_channel, sizeof(cfg->release_channel), "%s", RLP_FW_CHANNEL);
    cfg->auto_check_updates = 0; /* Disabled until an update source is configured */
    cfg->check_interval_min = RLP_DEFAULT_CHECK_MIN;
    cfg->saved_net_count = 0;
    cfg->theme_bg = RLP_DEFAULT_THEME_BG;
    cfg->theme_surface = RLP_DEFAULT_THEME_SURFACE;
    cfg->theme_accent = RLP_DEFAULT_THEME_ACCENT;
    cfg->theme_text = RLP_DEFAULT_THEME_TEXT;
    cfg->ui_big_mode = 0;
    cfg->web_ui_enabled = 1;
    rlp_cfg_seal(cfg);
}

/* Reset to defaults, keeping a usable landscape touch calibration. */
void rlp_cfg_reset_keep_touch(rlp_config_t *cfg) {
    if (!cfg) return;
    bool keep = rlp_cfg_touch_cal_usable(cfg) && (cfg->rotation == 1U || cfg->rotation == 3U);
    uint8_t old_rot = cfg->rotation;
    uint8_t inv_x = cfg->touch_invert_x;
    uint8_t inv_y = cfg->touch_invert_y;
    uint8_t swap_xy = cfg->touch_swap_xy;
    uint16_t cal[4];
    memcpy(cal, cfg->touch_cal, sizeof(cal));

    rlp_cfg_set_defaults(cfg);
    if (!keep) return;

    cfg->touch_cal_valid = 1;
    memcpy(cfg->touch_cal, cal, sizeof(cal));
    cfg->touch_invert_x = (inv_x <= 1U) ? inv_x : 0U;
    cfg->touch_invert_y = (inv_y <= 1U) ? inv_y : 0U;
    cfg->touch_swap_xy = (swap_xy <= 1U) ? swap_xy : 0U;
    if (old_rot == 3U && cfg->rotation == 1U) {
        cfg->touch_invert_x = cfg->touch_invert_x ? 0U : 1U;
        cfg->touch_invert_y = cfg->touch_invert_y ? 0U : 1U;
    }
    rlp_cfg_seal(cfg);
}

void rlp_cfg_seal(rlp_config_t *cfg) {
    if (!cfg) return;
    cfg->magic = RLP_CFG_MAGIC_V4;
    cfg->schema_ver = RLP_CONFIG_SCHEMA_VER;
    cfg->crc32 = 0;
    cfg->crc32 = rlp_crc32_compute(cfg, offsetof(rlp_config_t, crc32));
}

bool rlp_cfg_validate(const rlp_config_t *cfg) {
    if (!cfg) return false;
    if (cfg->magic != RLP_CFG_MAGIC_V4) return false;
    if (cfg->schema_ver != RLP_CONFIG_SCHEMA_VER) return false;
    if (rlp_crc32_compute(cfg, offsetof(rlp_config_t, crc32)) != cfg->crc32) return false;
    if (cfg->brightness < 25 || cfg->rotation > 3) return false;
    if (cfg->device_name[0] == '\0') return false;
    if (cfg->saved_net_count > RLP_MAX_SAVED_NETS) return false;
    return true;
}

bool rlp_cfg_touch_cal_usable(const rlp_config_t *cfg) {
    if (!cfg || cfg->touch_cal_valid != 1) return false;
    for (int i = 0; i < 4; ++i) {
        if (cfg->touch_cal[i] > 4095U) return false;
    }
    int32_t span_x = (int32_t)cfg->touch_cal[1] - (int32_t)cfg->touch_cal[0];
    int32_t span_y = (int32_t)cfg->touch_cal[3] - (int32_t)cfg->touch_cal[2];
    return (span_x >= 400 && span_y >= 400);
}

bool rlp_cfg_sanitize(rlp_config_t *cfg) {
    if (!cfg) return false;
    bool changed = false;
    if (cfg->magic != RLP_CFG_MAGIC_V4 || cfg->schema_ver != RLP_CONFIG_SCHEMA_VER) {
        rlp_cfg_set_defaults(cfg);
        return true;
    }
    if (cfg->brightness < 25) { cfg->brightness = 25; changed = true; }
    if (cfg->rotation != 1U && cfg->rotation != 3U) {
        cfg->rotation = 1U;
        cfg->touch_cal_valid = 0;
        changed = true;
    }
    if (cfg->auto_dim > 1)    { cfg->auto_dim = 0;    changed = true; }
    if (cfg->log_level > 2)   { cfg->log_level = 0;   changed = true; }
    if (cfg->touch_invert_x > 1) { cfg->touch_invert_x = 0; changed = true; }
    if (cfg->touch_invert_y > 1) { cfg->touch_invert_y = 0; changed = true; }
    if (cfg->touch_swap_xy > 1)  { cfg->touch_swap_xy = 0;  changed = true; }
    if (cfg->touch_cal_valid != 0 && !rlp_cfg_touch_cal_usable(cfg)) {
        cfg->touch_cal_valid = 0;
        changed = true;
    }
    if (cfg->auto_check_updates > 1) { cfg->auto_check_updates = 0; changed = true; }
    /* Block accidental auto-checks against empty or legacy separate Arduino repo */
    if (cfg->repo_owner[0] == '\0' && cfg->repo_name[0] == '\0') {
        snprintf(cfg->repo_owner, sizeof(cfg->repo_owner), "%s", RLP_DEFAULT_REPO_OWNER);
        snprintf(cfg->repo_name, sizeof(cfg->repo_name), "%s", RLP_DEFAULT_REPO_NAME);
    }
    if (cfg->repo_owner[0] == '\0' || cfg->repo_name[0] == '\0' ||
        strcasecmp(cfg->repo_name, "RLPhantom24") == 0) {
        if (cfg->auto_check_updates != 0) {
            cfg->auto_check_updates = 0;
            changed = true;
        }
    }
    if (cfg->check_interval_min < 5 || cfg->check_interval_min > 1440) {
        cfg->check_interval_min = RLP_DEFAULT_CHECK_MIN;
        changed = true;
    }
    if (cfg->saved_net_count > RLP_MAX_SAVED_NETS) {
        cfg->saved_net_count = RLP_MAX_SAVED_NETS;
        changed = true;
    }
    cfg->device_name[sizeof(cfg->device_name) - 1] = '\0';
    cfg->repo_owner[sizeof(cfg->repo_owner) - 1] = '\0';
    cfg->repo_name[sizeof(cfg->repo_name) - 1] = '\0';
    cfg->repo_branch[sizeof(cfg->repo_branch) - 1] = '\0';
    cfg->release_channel[sizeof(cfg->release_channel) - 1] = '\0';
    cfg->declined_version[sizeof(cfg->declined_version) - 1] = '\0';
    if (cfg->device_name[0] == '\0') {
        snprintf(cfg->device_name, sizeof(cfg->device_name), "%s", RLP_BRAND_NAME);
        changed = true;
    }
    if (cfg->repo_branch[0] == '\0') {
        snprintf(cfg->repo_branch, sizeof(cfg->repo_branch), "%s", RLP_DEFAULT_REPO_BRANCH);
        changed = true;
    }
    if (strcmp(cfg->release_channel, "stable") != 0 &&
        strcmp(cfg->release_channel, "beta") != 0 &&
        strcmp(cfg->release_channel, "dev") != 0) {
        snprintf(cfg->release_channel, sizeof(cfg->release_channel), "stable");
        changed = true;
    }
    uint32_t masked_bg = cfg->theme_bg & 0x00FFFFFFU;
    uint32_t masked_sf = cfg->theme_surface & 0x00FFFFFFU;
    uint32_t masked_ac = cfg->theme_accent & 0x00FFFFFFU;
    uint32_t masked_tx = cfg->theme_text & 0x00FFFFFFU;
    if (masked_bg != cfg->theme_bg || masked_sf != cfg->theme_surface ||
        masked_ac != cfg->theme_accent || masked_tx != cfg->theme_text) {
        cfg->theme_bg = masked_bg;
        cfg->theme_surface = masked_sf;
        cfg->theme_accent = masked_ac;
        cfg->theme_text = masked_tx;
        changed = true;
    }
    if (cfg->theme_text == cfg->theme_bg) {
        cfg->theme_text = RLP_DEFAULT_THEME_TEXT;
        changed = true;
    }
    if (cfg->ui_big_mode > 1)    { cfg->ui_big_mode = 0;    changed = true; }
    if (cfg->web_ui_enabled > 1) { cfg->web_ui_enabled = 1; changed = true; }
    rlp_cfg_seal(cfg);
    return changed;
}

bool rlp_cfg_migrate_v3(const rlp_config_v3_t *old_cfg, rlp_config_t *out_cfg) {
    if (!old_cfg || !out_cfg) return false;
    if (old_cfg->magic != RLP_CFG_MAGIC_V3 || old_cfg->schema_ver != 3) return false;
    if (rlp_crc32_compute(old_cfg, offsetof(rlp_config_v3_t, crc32)) != old_cfg->crc32) return false;

    rlp_cfg_set_defaults(out_cfg);
    snprintf(out_cfg->device_name, sizeof(out_cfg->device_name), "%s", old_cfg->device_name);
    out_cfg->brightness = old_cfg->brightness;
    out_cfg->rotation = old_cfg->rotation;
    out_cfg->sleep_timeout_s = old_cfg->sleep_timeout_s;
    out_cfg->auto_dim = old_cfg->auto_dim;
    out_cfg->log_level = old_cfg->log_level;
    out_cfg->touch_cal_valid = old_cfg->touch_cal_valid;
    out_cfg->touch_invert_x = old_cfg->touch_invert_x;
    out_cfg->touch_invert_y = old_cfg->touch_invert_y;
    out_cfg->touch_swap_xy = old_cfg->touch_swap_xy;
    memcpy(out_cfg->touch_cal, old_cfg->touch_cal, sizeof(out_cfg->touch_cal));
    snprintf(out_cfg->repo_owner, sizeof(out_cfg->repo_owner), "%s", old_cfg->repo_owner);
    snprintf(out_cfg->repo_name, sizeof(out_cfg->repo_name), "%s", old_cfg->repo_name);
    snprintf(out_cfg->repo_branch, sizeof(out_cfg->repo_branch), "%s", old_cfg->repo_branch);
    snprintf(out_cfg->release_channel, sizeof(out_cfg->release_channel), "%s", old_cfg->release_channel);
    out_cfg->auto_check_updates = old_cfg->auto_check_updates;
    out_cfg->check_interval_min = old_cfg->check_interval_min;
    snprintf(out_cfg->declined_version, sizeof(out_cfg->declined_version), "%s", old_cfg->declined_version);
    out_cfg->saved_net_count = (old_cfg->saved_net_count <= RLP_MAX_SAVED_NETS)
                               ? old_cfg->saved_net_count : RLP_MAX_SAVED_NETS;
    memcpy(out_cfg->saved_nets, old_cfg->saved_nets, sizeof(out_cfg->saved_nets));
    out_cfg->theme_bg = old_cfg->theme_bg;
    out_cfg->theme_surface = old_cfg->theme_surface;
    out_cfg->theme_accent = old_cfg->theme_accent;
    out_cfg->theme_text = old_cfg->theme_text;
    rlp_cfg_sanitize(out_cfg);
    return true;
}

bool rlp_cfg_migrate_v2(const rlp_config_v2_t *old_cfg, rlp_config_t *out_cfg) {
    if (!old_cfg || !out_cfg) return false;
    if (old_cfg->magic != RLP_CFG_MAGIC_V2 || old_cfg->schema_ver != 2) return false;
    if (rlp_crc32_compute(old_cfg, offsetof(rlp_config_v2_t, crc32)) != old_cfg->crc32) return false;

    rlp_cfg_set_defaults(out_cfg);
    snprintf(out_cfg->device_name, sizeof(out_cfg->device_name), "%s", old_cfg->device_name);
    out_cfg->brightness = old_cfg->brightness;
    out_cfg->rotation = old_cfg->rotation;
    out_cfg->sleep_timeout_s = old_cfg->sleep_timeout_s;
    out_cfg->auto_dim = old_cfg->auto_dim;
    out_cfg->log_level = old_cfg->log_level;
    out_cfg->touch_cal_valid = old_cfg->touch_cal_valid;
    out_cfg->touch_invert_x = old_cfg->touch_invert_x;
    out_cfg->touch_invert_y = old_cfg->touch_invert_y;
    out_cfg->touch_swap_xy = old_cfg->touch_swap_xy;
    memcpy(out_cfg->touch_cal, old_cfg->touch_cal, sizeof(out_cfg->touch_cal));
    snprintf(out_cfg->repo_owner, sizeof(out_cfg->repo_owner), "%s", old_cfg->repo_owner);
    snprintf(out_cfg->repo_name, sizeof(out_cfg->repo_name), "%s", old_cfg->repo_name);
    snprintf(out_cfg->repo_branch, sizeof(out_cfg->repo_branch), "%s", old_cfg->repo_branch);
    snprintf(out_cfg->release_channel, sizeof(out_cfg->release_channel), "%s", old_cfg->release_channel);
    out_cfg->auto_check_updates = old_cfg->auto_check_updates;
    out_cfg->check_interval_min = old_cfg->check_interval_min;
    snprintf(out_cfg->declined_version, sizeof(out_cfg->declined_version), "%s", old_cfg->declined_version);
    out_cfg->saved_net_count = (old_cfg->saved_net_count <= RLP_MAX_SAVED_NETS)
                               ? old_cfg->saved_net_count : RLP_MAX_SAVED_NETS;
    memcpy(out_cfg->saved_nets, old_cfg->saved_nets, sizeof(out_cfg->saved_nets));
    rlp_cfg_sanitize(out_cfg);
    return true;
}

bool rlp_cfg_migrate_v1(const rlp_config_v1_t *old_cfg, rlp_config_t *out_cfg) {
    if (!old_cfg || !out_cfg) return false;
    if (old_cfg->magic != RLP_CFG_MAGIC_V1 || old_cfg->schema_ver != 1) return false;
    if (rlp_crc32_compute(old_cfg, offsetof(rlp_config_v1_t, crc32)) != old_cfg->crc32) return false;

    rlp_cfg_set_defaults(out_cfg);
    snprintf(out_cfg->device_name, sizeof(out_cfg->device_name), "%s", old_cfg->device_name);
    out_cfg->brightness = old_cfg->brightness;
    out_cfg->rotation = old_cfg->rotation;
    out_cfg->auto_dim = old_cfg->auto_dim;
    out_cfg->log_level = old_cfg->log_level;
    out_cfg->touch_cal_valid = old_cfg->touch_cal_valid;
    memcpy(out_cfg->touch_cal, old_cfg->touch_cal, sizeof(out_cfg->touch_cal));
    rlp_cfg_sanitize(out_cfg);
    return true;
}

bool rlp_cfg_upsert_wifi(rlp_config_t *cfg, const char *ssid, const char *pass) {
    if (!cfg || !ssid || ssid[0] == '\0') return false;
    for (uint8_t i = 0; i < cfg->saved_net_count; ++i) {
        if (strcmp(cfg->saved_nets[i].ssid, ssid) == 0) {
            snprintf(cfg->saved_nets[i].password, sizeof(cfg->saved_nets[i].password), "%s", pass ? pass : "");
            rlp_cfg_seal(cfg);
            return true;
        }
    }
    uint8_t slot = cfg->saved_net_count;
    if (slot >= RLP_MAX_SAVED_NETS) {
        /* Evict oldest (index 0) and shift down */
        for (uint8_t i = 1; i < RLP_MAX_SAVED_NETS; ++i) {
            cfg->saved_nets[i - 1] = cfg->saved_nets[i];
        }
        slot = RLP_MAX_SAVED_NETS - 1;
    } else {
        cfg->saved_net_count++;
    }
    snprintf(cfg->saved_nets[slot].ssid, sizeof(cfg->saved_nets[slot].ssid), "%s", ssid);
    snprintf(cfg->saved_nets[slot].password, sizeof(cfg->saved_nets[slot].password), "%s", pass ? pass : "");
    rlp_cfg_seal(cfg);
    return true;
}

bool rlp_cfg_remove_wifi(rlp_config_t *cfg, const char *ssid) {
    if (!cfg || !ssid) return false;
    for (uint8_t i = 0; i < cfg->saved_net_count; ++i) {
        if (strcmp(cfg->saved_nets[i].ssid, ssid) == 0) {
            for (uint8_t j = i + 1; j < cfg->saved_net_count; ++j) {
                cfg->saved_nets[j - 1] = cfg->saved_nets[j];
            }
            cfg->saved_net_count--;
            memset(&cfg->saved_nets[cfg->saved_net_count], 0, sizeof(rlp_wifi_cred_t));
            rlp_cfg_seal(cfg);
            return true;
        }
    }
    return false;
}
