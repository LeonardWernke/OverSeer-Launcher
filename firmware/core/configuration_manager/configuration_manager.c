#include "configuration_manager/configuration_manager.h"

#include <stdio.h>
#include <string.h>
#include "logging_manager/logging_manager.h"
#include "nvs.h"
#include "nvs_flash.h"

#define RLP_NVS_NS       "rlp_cfg"
#define RLP_NVS_SEC_NS   "rlp_sec"
#define RLP_NVS_KEY_BLOB "cfg_bin"
#define RLP_NVS_KEY_PREV "cfg_prev"
#define RLP_NVS_KEY_PAT      "gh_pat"
#define RLP_NVS_KEY_PIN      "web_pin"
#define RLP_NVS_KEY_UNSIGNED "sd_unsign"
#define RLP_NVS_KEY_LAST_APP "last_app"
#define RLP_CFG_BAK_PATH "/storage/config_backup.bin"
#define RLP_CFG_TMP_PATH "/storage/config_backup.tmp"

static rlp_config_t s_cfg;
static bool s_clean = false;

rlp_config_t *rlp_cfg_get(void) { return &s_cfg; }
bool rlp_cfg_loaded_cleanly(void) { return s_clean; }

esp_err_t rlp_cfg_load(void) {
    rlp_cfg_set_defaults(&s_cfg);
    s_clean = false;

    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_NVS_NS, NVS_READONLY, &h);
    if (err != ESP_OK) {
        rlp_log_event(RLP_LOG_WARN, "cfg", "No NVS config yet; using v4 defaults");
        return ESP_OK;
    }

    size_t sz = 0;
    err = nvs_get_blob(h, RLP_NVS_KEY_BLOB, NULL, &sz);
    if (err == ESP_OK && sz == sizeof(rlp_config_t)) {
        rlp_config_t loaded;
        if (nvs_get_blob(h, RLP_NVS_KEY_BLOB, &loaded, &sz) == ESP_OK && rlp_cfg_validate(&loaded)) {
            s_cfg = loaded;
            s_clean = true;
            nvs_close(h);
            if (rlp_cfg_sanitize(&s_cfg)) {
                rlp_cfg_save();
            }
            rlp_log_event(RLP_LOG_INFO, "cfg", "Loaded v4 config (big=%u web=%u auto=%u repo=%s/%s)",
                          s_cfg.ui_big_mode, s_cfg.web_ui_enabled, s_cfg.auto_check_updates,
                          s_cfg.repo_owner, s_cfg.repo_name);
            return ESP_OK;
        }
    } else if (err == ESP_OK && sz == sizeof(rlp_config_v3_t)) {
        rlp_config_v3_t old_v3;
        if (nvs_get_blob(h, RLP_NVS_KEY_BLOB, &old_v3, &sz) == ESP_OK &&
            rlp_cfg_migrate_v3(&old_v3, &s_cfg)) {
            nvs_close(h);
            rlp_cfg_save();
            rlp_log_event(RLP_LOG_INFO, "cfg", "Migrated config schema v3 -> v4");
            return ESP_OK;
        }
    } else if (err == ESP_OK && sz == sizeof(rlp_config_v2_t)) {
        rlp_config_v2_t old_v2;
        if (nvs_get_blob(h, RLP_NVS_KEY_BLOB, &old_v2, &sz) == ESP_OK &&
            rlp_cfg_migrate_v2(&old_v2, &s_cfg)) {
            nvs_close(h);
            rlp_cfg_save();
            rlp_log_event(RLP_LOG_INFO, "cfg", "Migrated config schema v2 -> v4");
            return ESP_OK;
        }
    } else if (err == ESP_OK && sz == sizeof(rlp_config_v1_t)) {
        rlp_config_v1_t old_cfg;
        if (nvs_get_blob(h, RLP_NVS_KEY_BLOB, &old_cfg, &sz) == ESP_OK &&
            rlp_cfg_migrate_v1(&old_cfg, &s_cfg)) {
            nvs_close(h);
            rlp_cfg_save();
            rlp_log_event(RLP_LOG_INFO, "cfg", "Migrated config schema v1 -> v4");
            return ESP_OK;
        }
    }
    nvs_close(h);

    rlp_log_event(RLP_LOG_WARN, "cfg", "Primary cfg invalid; trying previous-known-good NVS");
    nvs_handle_t hp = 0;
    if (nvs_open(RLP_NVS_NS, NVS_READONLY, &hp) == ESP_OK) {
        size_t psz = sizeof(rlp_config_t);
        rlp_config_t prev;
        if (nvs_get_blob(hp, RLP_NVS_KEY_PREV, &prev, &psz) == ESP_OK && rlp_cfg_validate(&prev)) {
            s_cfg = prev;
            nvs_close(hp);
            rlp_cfg_save();
            rlp_log_event(RLP_LOG_INFO, "cfg", "Recovered from previous-known-good cfg_prev");
            return ESP_OK;
        }
        nvs_close(hp);
    }

    rlp_log_event(RLP_LOG_WARN, "cfg", "Trying SPIFFS backup restore");
    if (rlp_cfg_restore_from_storage() == ESP_OK) {
        s_clean = true;
        return ESP_OK;
    }
    rlp_cfg_set_defaults(&s_cfg);
    rlp_cfg_save();
    return ESP_OK;
}

static esp_err_t save_config(bool keep_prev) {
    rlp_cfg_sanitize(&s_cfg);
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;

    /* Preserve previous-known-good blob before overwriting primary */
    rlp_config_t old_blob;
    size_t osz = sizeof(old_blob);
    if (keep_prev && nvs_get_blob(h, RLP_NVS_KEY_BLOB, &old_blob, &osz) == ESP_OK && rlp_cfg_validate(&old_blob)) {
        nvs_set_blob(h, RLP_NVS_KEY_PREV, &old_blob, sizeof(old_blob));
    }

    err = nvs_set_blob(h, RLP_NVS_KEY_BLOB, &s_cfg, sizeof(s_cfg));
    if (err == ESP_OK && !keep_prev) err = nvs_set_blob(h, RLP_NVS_KEY_PREV, &s_cfg, sizeof(s_cfg));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) {
        s_clean = true;
        rlp_log_event(RLP_LOG_INFO, "cfg", "Saved v4 config (crc=0x%08lX)", (unsigned long)s_cfg.crc32);
    }
    return err;
}

esp_err_t rlp_cfg_save(void) { return save_config(true); }
esp_err_t rlp_cfg_save_scrubbed(void) { return save_config(false); }

esp_err_t rlp_cfg_reset_defaults(void) {
    rlp_cfg_reset_keep_touch(&s_cfg);
    rlp_sec_clear_allow_unsigned_apps();
    return rlp_cfg_save_scrubbed();
}

esp_err_t rlp_cfg_backup_to_storage(void) {
    rlp_cfg_sanitize(&s_cfg);
    /* Atomic write: tmp file -> flush -> rename over live backup */
    FILE *f = fopen(RLP_CFG_TMP_PATH, "wb");
    if (!f) return ESP_FAIL;
    size_t n = fwrite(&s_cfg, 1, sizeof(s_cfg), f);
    fflush(f);
    fclose(f);
    if (n != sizeof(s_cfg)) {
        remove(RLP_CFG_TMP_PATH);
        return ESP_FAIL;
    }
    remove(RLP_CFG_BAK_PATH);
    if (rename(RLP_CFG_TMP_PATH, RLP_CFG_BAK_PATH) != 0) {
        remove(RLP_CFG_TMP_PATH);
        return ESP_FAIL;
    }
    rlp_log_event(RLP_LOG_INFO, "cfg", "Atomic backup saved to %s", RLP_CFG_BAK_PATH);
    return ESP_OK;
}

esp_err_t rlp_cfg_restore_from_storage(void) {
    FILE *f = fopen(RLP_CFG_BAK_PATH, "rb");
    if (!f) return ESP_ERR_NOT_FOUND;
    rlp_config_t bak;
    size_t n = fread(&bak, 1, sizeof(bak), f);
    fclose(f);
    if (n != sizeof(bak) || !rlp_cfg_validate(&bak)) return ESP_ERR_INVALID_CRC;
    s_cfg = bak;
    rlp_log_event(RLP_LOG_INFO, "cfg", "Restored config from backup");
    return rlp_cfg_save();
}

esp_err_t rlp_sec_set_github_token(const char *token) {
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_NVS_SEC_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    if (!token || token[0] == '\0') {
        nvs_erase_key(h, RLP_NVS_KEY_PAT);
    } else {
        err = nvs_set_str(h, RLP_NVS_KEY_PAT, token);
    }
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    rlp_log_event(RLP_LOG_INFO, "sec", "GitHub token updated (present=%d)", (token && token[0]) ? 1 : 0);
    return err;
}

bool rlp_sec_has_github_token(void) {
    nvs_handle_t h = 0;
    if (nvs_open(RLP_NVS_SEC_NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t sz = 0;
    esp_err_t err = nvs_get_str(h, RLP_NVS_KEY_PAT, NULL, &sz);
    nvs_close(h);
    return (err == ESP_OK && sz > 1);
}

bool rlp_sec_get_github_token(char *out_buf, size_t out_len) {
    if (!out_buf || out_len < 2) return false;
    out_buf[0] = '\0';
    nvs_handle_t h = 0;
    if (nvs_open(RLP_NVS_SEC_NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t sz = out_len;
    esp_err_t err = nvs_get_str(h, RLP_NVS_KEY_PAT, out_buf, &sz);
    nvs_close(h);
    return (err == ESP_OK && out_buf[0] != '\0');
}

esp_err_t rlp_sec_clear_github_token(void) {
    return rlp_sec_set_github_token("");
}

static bool is_valid_6digit_pin(const char *pin) {
    if (!pin || strlen(pin) != 6) return false;
    for (int i = 0; i < 6; ++i) {
        if (pin[i] < '0' || pin[i] > '9') return false;
    }
    return true;
}

esp_err_t rlp_sec_set_web_pin(const char *pin) {
    if (!is_valid_6digit_pin(pin)) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_NVS_SEC_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_str(h, RLP_NVS_KEY_PIN, pin);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    rlp_log_event(RLP_LOG_INFO, "sec", "Custom Web Admin PIN updated");
    return err;
}

bool rlp_sec_has_custom_web_pin(void) {
    char tmp[8];
    return rlp_sec_get_web_pin(tmp, sizeof(tmp));
}

bool rlp_sec_get_web_pin(char *out_buf, size_t out_len) {
    if (!out_buf || out_len < 7) return false;
    out_buf[0] = '\0';
    nvs_handle_t h = 0;
    if (nvs_open(RLP_NVS_SEC_NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t sz = out_len;
    esp_err_t err = nvs_get_str(h, RLP_NVS_KEY_PIN, out_buf, &sz);
    nvs_close(h);
    if (err == ESP_OK && is_valid_6digit_pin(out_buf)) return true;
    out_buf[0] = '\0';
    return false;
}

esp_err_t rlp_sec_clear_web_pin(void) {
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_NVS_SEC_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    nvs_erase_key(h, RLP_NVS_KEY_PIN);
    err = nvs_commit(h);
    nvs_close(h);
    rlp_log_event(RLP_LOG_INFO, "sec", "Custom Web Admin PIN cleared (random per-boot)");
    return err;
}

esp_err_t rlp_sec_set_allow_unsigned_apps(bool allow) {
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_NVS_SEC_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(h, RLP_NVS_KEY_UNSIGNED, allow ? 1U : 0U);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    rlp_log_event(RLP_LOG_WARN, "sec", "Unsigned SD apps %s", allow ? "ON" : "OFF");
    return err;
}

bool rlp_sec_get_allow_unsigned_apps(void) {
    nvs_handle_t h = 0;
    if (nvs_open(RLP_NVS_SEC_NS, NVS_READONLY, &h) != ESP_OK) return false;
    uint8_t v = 0;
    esp_err_t err = nvs_get_u8(h, RLP_NVS_KEY_UNSIGNED, &v);
    nvs_close(h);
    return (err == ESP_OK && v == 1U);
}

esp_err_t rlp_sec_clear_allow_unsigned_apps(void) {
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_NVS_SEC_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    esp_err_t e_err = nvs_erase_key(h, RLP_NVS_KEY_UNSIGNED);
    if (e_err == ESP_OK) err = nvs_commit(h);
    else if (e_err != ESP_ERR_NVS_NOT_FOUND) err = e_err;
    nvs_close(h);
    rlp_log_event(RLP_LOG_INFO, "sec", "Unsigned SD apps cleared (OFF)");
    return err;
}

esp_err_t rlp_sec_set_last_app_name(const char *name) {
    if (!name || name[0] == '\0') return rlp_sec_clear_last_app_name();
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_NVS_SEC_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_str(h, RLP_NVS_KEY_LAST_APP, name);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

bool rlp_sec_get_last_app_name(char *out_buf, size_t out_len) {
    if (!out_buf || out_len < 2) return false;
    out_buf[0] = '\0';
    nvs_handle_t h = 0;
    if (nvs_open(RLP_NVS_SEC_NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t sz = out_len;
    esp_err_t err = nvs_get_str(h, RLP_NVS_KEY_LAST_APP, out_buf, &sz);
    nvs_close(h);
    if (err == ESP_OK && out_buf[0] != '\0') return true;
    out_buf[0] = '\0';
    return false;
}

esp_err_t rlp_sec_clear_last_app_name(void) {
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(RLP_NVS_SEC_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    esp_err_t e_err = nvs_erase_key(h, RLP_NVS_KEY_LAST_APP);
    if (e_err == ESP_OK) err = nvs_commit(h);
    else if (e_err != ESP_ERR_NVS_NOT_FOUND) err = e_err;
    nvs_close(h);
    return err;
}
