#include "app_manager/app_install.h"
#include "app_manager/app_rules.h"
#include "app_manager/app_download.h"
#include "app_manager/app_fix_logic.h"
#include "app_manager/app_net.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "app_manager/app_prefs.h"
#include "app_manager/app_space.h"
#include "app_manager/app_stream_logic.h"
#include "app_manager/app_wide.h"
#include "app_manager/app_cal_logic.h"
#include "app_manager/sd_files_logic.h"
#include "configuration_manager/configuration_manager.h"
#include "board.h"
#include "app_manager/parts.h"
#if RLP_HAS_APP_FIX
#include "app_manager/monitor_image.h"
#endif
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/sha256.h"
#include "network_manager/http_stream.h"
#include "network_manager/network_manager.h"
#include "nvs.h"
#include "rlp_brand.h"
#include "storage_manager/fast_read.h"
#include "storage_manager/launcher_backup.h"
#include "storage_manager/sd_firmware.h"
#include "storage_manager/sd_firmware_logic.h"
#include "storage_manager/storage_manager.h"
#include "update_manager/crypto_verify.h"
#include "update_manager/update_manager.h"
#include "vault/vault.h"
#include "web_ui/web_server.h"

#define RLP_INST_CHUNK_SZ    4096U
#define RLP_INST_TASK_STK    8192U
#define RLP_INST_URL_STK     10240U
#define RLP_INST_SECTOR_SZ   4096U
#define RLP_INST_NVS_NS      "rlp_app"
#define RLP_INST_NVS_ORIGIN  "origin"
#define RLP_INST_NVS_RADIO   "radio"
#define RLP_KEPT_TABLE_AT     0x8000U
#define RLP_KEPT_APP_AT       0x10000U
#define RLP_KEPT_BLOCK        4096U
#define RLP_INST_NVS_AGAIN   "again" /* File to install again after a launcher update */

/* Internal sync helpers provided by app_data.c. */
extern esp_err_t rlp_data_backup_sync(const char *app_name, const rlp_space_plan_t *plan,
                                      bool report_status, char *out_msg, size_t msg_cap);
extern esp_err_t rlp_data_restore_sync(const char *app_name, const rlp_space_plan_t *plan,
                                       bool report_status, uint8_t *out_restored,
                                       char *out_msg, size_t msg_cap);
extern esp_err_t rlp_data_restore_nvs_sync(const char *app_name);
extern bool      rlp_data_has_backup_for(const char *app_name, const rlp_space_plan_t *plan);
extern bool      rlp_data_closed(const char *app_name, const rlp_space_plan_t *plan);

typedef struct {
    rlp_inst_src_t         src;
    uint8_t                flags;
    char                   path[208];
    char                   url[RLP_INST_URL_MAX + 1U];
    char                   name[RLP_INST_NAME_MAX + 1U];
    rlp_inst_origin_t      origin;
    uint32_t               total_file_size;
    uint32_t               streamed_bytes;

    bool                   has_sig;
    uint8_t                sig_buf[RLP_SD_FW_SIG_MAX];
    size_t                 sig_len;

    bool                   staging;
    bool                   is_launcher;
    bool                   have_plan;
    bool                   nvs_touched; /* App bytes went over the old settings */
    bool                   wide;        /* Large app (app_wide.h) */
    bool                   was_wide;    /* So was the one before */
    bool                   hash_appended;
    FILE                  *head_fp;     /* First part of a large app */
    uint32_t               tail_erased_to;
    uint32_t               tail_limit;      /* End of the app's part of the app space */
    uint8_t                head_digest[32];
    bool                   app_sha_on;
    bool                   data_sha_on[RLP_SPACE_MAX_DATA];
    bool                   data_non_ff[RLP_SPACE_MAX_DATA];
    uint32_t               data_erased_to[RLP_SPACE_MAX_DATA];
    uint32_t               data_written[RLP_SPACE_MAX_DATA];
    uint32_t               app_written;
    uint32_t               app_len;

    rlp_space_plan_t       plan;
    uint8_t                plan_of[RLP_SPACE_MAX_DATA]; /* File part -> place in the plan */
    uint32_t               app_max;
    mbedtls_sha256_context app_sha;
    mbedtls_sha256_context data_sha[RLP_SPACE_MAX_DATA];
    uint8_t                app_digest[32];
    uint8_t                data_digest[RLP_SPACE_MAX_DATA][32];
    char                   app_desc_name[32];
    char                   app_version[32];

    FILE                  *save_fp;
    char                   save_dst[RLP_FW_PATH_MAX];
    char                   save_tmp[136];
    bool                   copying;     /* Also keep raw incoming bytes on SD */
    bool                   save_failed; /* SD copy dropped; install continues */
    char                   sd_app_id[RLP_FML_SRC_APP_LEN + 1U];

    rlp_stream_t           stream;
    bool                   sized;       /* The size rule corrected the picture */
    uint8_t                radio;       /* RLP_INST_RADIO_... */
    bool                   longer;      /* The app got one more part: longer than in the file */
    uint32_t               net_at;      /* Room for the module of app_net.h: place and address, 0: none */
    uint32_t               net_addr;
    bool                   net_missing; /* Asked for, but it does not fit this app */
    void                  *monitor;     /* The monitor from the card, while it is needed */
    bool                   no_monitor;  /* Asked for, but the card does not have it */
    rlp_fix_t             *fix;         /* Display fixes, NULL: the app is written as it is */
    bool                   old_data_saved;
    bool                   verified_ok;
    bool                   need_invalidate;
    esp_err_t              err;
    char                   msg[80];
    uint8_t                last_pct;
} inst_ctx_t;

static SemaphoreHandle_t s_lock = NULL;
static rlp_inst_status_t s_status;
static volatile bool     s_cancel = false;
static inst_ctx_t       *s_push_ctx = NULL;

static void set_err(inst_ctx_t *c, esp_err_t err, const char *msg) {
    if (c->err == ESP_OK) {
        c->err = err;
        snprintf(c->msg, sizeof(c->msg), "%.79s", msg ? msg : "Install failed");
    }
}

static void update_progress(inst_ctx_t *c, uint8_t pct, uint32_t done_bytes, const char *msg) {
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.pct = pct;
    s_status.done_kb = done_bytes / 1024U;
    if (c->total_file_size > 0) s_status.total_kb = c->total_file_size / 1024U;
    if (msg) snprintf(s_status.msg, sizeof(s_status.msg), "%.79s", msg);
    xSemaphoreGive(s_lock);
    c->last_pct = pct;
}

static rlp_sd_sig_result_t map_sig(rlp_sig_status_t st) {
    switch (st) {
        case RLP_SIG_VERIFIED:    return RLP_SD_SIG_OK;
        case RLP_SIG_NO_PUBKEY:   return RLP_SD_SIG_NO_PUBKEY;
        case RLP_SIG_REVOKED_KEY: return RLP_SD_SIG_REVOKED_KEY;
        case RLP_SIG_INVALID:     return RLP_SD_SIG_INVALID;
        default:                  return RLP_SD_SIG_ERROR;
    }
}

static void set_name(inst_ctx_t *c, const char *name) {
    snprintf(c->name, sizeof(c->name), "%.63s", name);
    for (char *p = c->name; *p; ++p) {
        if ((unsigned char)*p < 0x20U || *p == 0x7F) *p = ' ';
    }
}

static void drop_save(inst_ctx_t *c, bool failed) {
    if (c->save_fp) {
        fclose(c->save_fp);
        c->save_fp = NULL;
    }
    if (c->save_tmp[0]) {
        unlink(c->save_tmp);
        c->save_tmp[0] = '\0';
    }
    c->save_dst[0] = '\0';
    c->copying = false;
    if (failed) c->save_failed = true;
}

static void setup_copy_paths(inst_ctx_t *c) {
    rlp_fw_pick_path(c->name, c->origin.fid, c->save_dst);
    snprintf(c->save_tmp, sizeof(c->save_tmp), "%s.part", c->save_dst);
    c->copying = true;
}

static void save_copy_write(inst_ctx_t *c, const uint8_t *data, size_t len) {
    if (!c->copying || len == 0U) return;
    if (!c->save_fp) {
        if (c->total_file_size > 0U && !rlp_fw_has_room(c->total_file_size)) {
            drop_save(c, true);
            return;
        }
        c->save_fp = fopen(c->save_tmp, "wb");
        if (!c->save_fp) {
            drop_save(c, true);
            return;
        }
        setvbuf(c->save_fp, NULL, _IOFBF, RLP_FAST_FILE_BUF); /* The network brings pieces of any size */
    }
    if (fwrite(data, 1, len, c->save_fp) != len) {
        drop_save(c, true);
    }
}

static void save_copy_finish(inst_ctx_t *c) {
    if (!c->copying) return;
    bool ok = false;
    if (c->save_fp) {
        ok = (fflush(c->save_fp) == 0);
        ok = (fclose(c->save_fp) == 0) && ok;
        c->save_fp = NULL;
    }
    if (ok) ok = rlp_fw_rename_over(c->save_tmp, c->save_dst);
    if (ok) {
        c->save_tmp[0] = '\0';
        c->copying = false;
    } else {
        drop_save(c, true);
    }
}

static void read_src_sidecar(inst_ctx_t *c) {
    rlp_fml_src_t sc;
    if (!rlp_fw_load_src(c->path, &sc)) return;
    if (sc.name[0]) {
        set_name(c, sc.name);
        if (s_lock) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            snprintf(s_status.name, sizeof(s_status.name), "%.63s", c->name);
            xSemaphoreGive(s_lock);
        }
    }
    snprintf(c->origin.fid, sizeof(c->origin.fid), "%.39s", sc.fid);
    snprintf(c->origin.version, sizeof(c->origin.version), "%.23s", sc.version);
    snprintf(c->origin.date, sizeof(c->origin.date), "%.10s", sc.date);
    snprintf(c->sd_app_id, sizeof(c->sd_app_id), "%.16s", sc.app);
}

static void free_sha_contexts(inst_ctx_t *c) {
    if (c->app_sha_on) {
        mbedtls_sha256_free(&c->app_sha);
        c->app_sha_on = false;
    }
    for (uint8_t i = 0; i < RLP_SPACE_MAX_DATA; ++i) {
        if (c->data_sha_on[i]) {
            mbedtls_sha256_free(&c->data_sha[i]);
            c->data_sha_on[i] = false;
        }
    }
}

static bool has_non_ff(const uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        if (buf[i] != 0xFFU) return true;
    }
    return false;
}

/* The flash erases 64 KB at once much faster than 16 times 4 KB, so erase up to the next such border.
 * end and limit count from the start of the app space, which is at such a border itself. */
static uint32_t erase_ahead(uint32_t end, uint32_t limit) {
    const uint32_t border = (end + 0xFFFFU) & ~0xFFFFU;
    return border < limit ? border : limit > end ? limit : end;
}

static uint32_t align_up_4k(uint32_t v) {
    return (v + (RLP_INST_SECTOR_SZ - 1U)) & ~(RLP_INST_SECTOR_SZ - 1U);
}

/* Rest of a large app, behind the launcher. at counts from the start of the app space. */
static esp_err_t write_tail(inst_ctx_t *c, uint32_t at, const uint8_t *data, uint32_t len) {
    const esp_partition_t *reg = rlp_space_region();
    uint32_t end = align_up_4k(at + len);
    esp_err_t err = ESP_OK;
    if (end > c->tail_erased_to) {
        end = erase_ahead(end, c->tail_limit);
        err = esp_partition_erase_range(reg, c->tail_erased_to, end - c->tail_erased_to);
        c->tail_erased_to = end;
    }
    return err == ESP_OK ? esp_partition_write(reg, at, data, len) : err;
}

/* The app does not fit behind the launcher: give it the launcher's space too. What is already in
 * flash moves: the first part to the card, the rest to the front. False: not possible. */
static bool go_wide(inst_ctx_t *c) {
    if (c->wide || c->is_launcher || !rlp_wide_possible()) return false;
    for (uint8_t i = 0; i < c->plan.count; ++i) {
        if (c->data_written[i] > 0) return false;
    }
    rlp_space_plan_t plan = c->plan;
    plan.wide = true;
    rlp_space_plan_t probe = plan;
    if (rlp_space_plan(c->app_written + 1U, &probe) != RLP_SPACE_OK) return false;

    uint32_t end = RLP_WIDE_NVS_OFFSET;
    for (uint8_t i = plan.count; i > 0 && plan.data[i - 1U].has_content; --i) {
        plan.data[i - 1U].size = align_up_4k(plan.data[i - 1U].size);
        end -= plan.data[i - 1U].size;
        plan.data[i - 1U].offset = end;
    }
    c->tail_limit = end;
    if (!rlp_wide_has_loader()) {
        set_err(c, ESP_ERR_NOT_FOUND, "Large app: a file is missing on the SD card. Connect Wi-Fi");
        return false;
    }

    uint8_t *buf = malloc(RLP_INST_CHUNK_SZ);
    c->head_fp = buf ? rlp_wide_create() : NULL;
    bool ok = c->head_fp && rlp_update_stage_go_wide() == ESP_OK;
    c->wide = c->head_fp != NULL;
    c->need_invalidate = true;
    if (ok) c->staging = false;
    if (ok && c->app_written > 0) update_progress(c, c->last_pct, c->streamed_bytes, "Large app: using the SD card...");
    const esp_partition_t *reg = rlp_space_region();
    for (uint32_t at = 0; ok && at < c->app_written; at += RLP_INST_CHUNK_SZ) {
        const uint32_t n = c->app_written - at < RLP_INST_CHUNK_SZ ? c->app_written - at : RLP_INST_CHUNK_SZ;
        ok = !s_cancel && esp_partition_read(reg, at, buf, n) == ESP_OK &&
             (at < RLP_WIDE_HEAD ? fwrite(buf, 1, n, c->head_fp) == n
                                 : write_tail(c, at - RLP_WIDE_HEAD, buf, n) == ESP_OK);
        vTaskDelay(1);
    }
    free(buf);
    if (!ok) {
        set_err(c, ESP_FAIL, c->head_fp ? "SD card write failed" : "Large app: not enough space on the SD card");
        return false;
    }

    plan.own_nvs = true;
    c->plan = plan;
    c->app_max = end + RLP_WIDE_HEAD;
    rlp_log_event(RLP_LOG_INFO, "inst", "Large app: up to %lu KB", (unsigned long)(c->app_max / 1024U));
    return true;
}

static bool write_wide(inst_ctx_t *c, uint32_t off, const uint8_t *data, size_t len) {
    if (off < RLP_WIDE_HEAD) {
        const size_t n = len < RLP_WIDE_HEAD - off ? len : RLP_WIDE_HEAD - off;
        if (fwrite(data, 1, n, c->head_fp) != n) return false;
        off += (uint32_t)n;
        data += n;
        len -= n;
    }
    return len == 0 || write_tail(c, off - RLP_WIDE_HEAD, data, (uint32_t)len) == ESP_OK;
}

/* Reads the written app back. off goes up in chunks, so a chunk never crosses the border. */
static bool read_back(inst_ctx_t *c, uint32_t off, uint8_t *buf, uint32_t n) {
    if (!c->wide) return rlp_update_stage_read(off, buf, n) == ESP_OK;
    if (off < RLP_WIDE_HEAD) return fread(buf, 1, n, c->head_fp) == n;
    return esp_partition_read(rlp_space_region(), off - RLP_WIDE_HEAD, buf, n) == ESP_OK;
}

static bool cb_header(void *user, const rlp_str_header_t *hdr) {
    inst_ctx_t *c = (inst_ctx_t *)user;
    const rlp_ota_status_t *ota = rlp_update_get_status();

    snprintf(c->app_desc_name, sizeof(c->app_desc_name), "%.31s", hdr->app_name);
    snprintf(c->app_version, sizeof(c->app_version), "%.31s", hdr->app_version);
    c->hash_appended = hdr->hash_appended;
    if (c->name[0] == '\0' && hdr->app_name[0] != '\0') {
        set_name(c, hdr->app_name);
        if (s_lock) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            snprintf(s_status.name, sizeof(s_status.name), "%.63s", c->name);
            xSemaphoreGive(s_lock);
        }
    }

    c->is_launcher = rlp_update_is_launcher_name(hdr->app_name);
    if (c->is_launcher) {
        if (c->copying) drop_save(c, false);
        if (!c->has_sig) {
            set_err(c, ESP_ERR_NOT_ALLOWED, "Launcher update needs signature");
            return false;
        }
        if (ota->max_launcher_bytes == 0) {
            set_err(c, ESP_ERR_INVALID_SIZE, "Launcher slot missing");
            return false;
        }
    }

    if ((c->flags & RLP_INST_F_START) && !c->is_launcher && !ota->return_supported) {
        set_err(c, ESP_ERR_NOT_SUPPORTED, "Needs USB bootloader update");
        return false;
    }

    /* Parts without content in the file come first: they can shrink without moving the parts
     * that do have content, so those can be written before the app length is known. */
    memset(&c->plan, 0, sizeof(c->plan));
    memset(c->plan_of, 0xFF, sizeof(c->plan_of));
    c->have_plan = false;
    bool need_wide = false; /* The data alone is too big already */
    c->app_max = c->is_launcher ? ota->max_launcher_bytes : ota->max_app_bytes;
    c->plan.own_nvs = !c->is_launcher && rlp_space_can_write();
    if (!c->is_launcher && rlp_space_supported() &&
        hdr->data_count > 0 && !(c->flags & RLP_INST_F_NO_DATA)) {
        for (int with_content = 0; with_content <= 1; ++with_content) {
            for (uint8_t i = 0; i < hdr->data_count && i < RLP_SPACE_MAX_DATA; ++i) {
                bool content = c->total_file_size == 0 || hdr->data[i].file_offset < c->total_file_size;
                if (content != (with_content == 1)) continue;
                c->plan_of[i] = c->plan.count;
                rlp_space_data_t *d = &c->plan.data[c->plan.count++];
                memcpy(d->label, hdr->data[i].label, sizeof(d->label));
                d->subtype = hdr->data[i].subtype;
                d->size = hdr->data[i].size;
                d->has_content = content;
            }
        }
        rlp_space_plan_t probe = c->plan;
        rlp_space_err_t pe = rlp_space_plan(1U, &probe);
        need_wide = pe == RLP_SPACE_DATA_TOO_BIG && rlp_wide_possible();
        if (pe != RLP_SPACE_OK && !need_wide) {
            set_err(c, ESP_ERR_INVALID_SIZE, pe == RLP_SPACE_DATA_TOO_BIG
                        ? "Fits only without data files" : "Unusual data areas: install without data");
            return false;
        }
        const uint32_t space = c->plan.own_nvs ? RLP_SPACE_NVS_OFFSET : RLP_SPACE_SIZE;
        uint32_t end = space;
        for (uint8_t i = c->plan.count; i > 0 && !need_wide; --i) {
            rlp_space_data_t *d = &c->plan.data[i - 1U];
            if (!d->has_content) break;
            d->size = align_up_4k(d->size);
            end -= d->size;
            d->offset = end;
        }
        if (end < space) c->app_max = end; /* Else a large app may take the settings partition too */
        c->have_plan = true;
    }

    /* Otherwise the new app would start without its saved data. */
    if (!c->is_launcher && rlp_pref_get(RLP_PREF_KEEP_DATA) && rlp_vault_locked() &&
        rlp_data_closed(c->name[0] ? c->name : hdr->app_name, &c->plan)) {
        set_err(c, ESP_ERR_INVALID_STATE, "Saved data is encrypted: open the vault first");
        return false;
    }

    /* The old app's data goes to the card before its space is reused. */
    update_progress(c, 0, 0, "Saving old app data...");
    esp_err_t oe = rlp_inst_save_old_data();
    if (oe == ESP_OK) {
        c->old_data_saved = true;
    } else if (oe != ESP_ERR_NOT_FOUND) {
        set_err(c, oe, oe == ESP_ERR_INVALID_STATE ? "Open the vault first, or turn off Keep app data"
                                                   : "Old app data not saved. Free card space or turn off Keep app data");
        return false;
    }

    if (c->is_launcher) {
        const esp_err_t ke = rlp_inst_keep_app();
        if (ke != ESP_OK) {
            set_err(c, ke, "Installed app not saved. Free card space or remove the app");
            return false;
        }
    }
    rlp_space_plan_t old;
    rlp_space_current(&old);
    c->was_wide = old.wide;
    if ((c->is_launcher || old.wide) && rlp_space_supported()) {
        esp_err_t re = rlp_space_reset();
        if (re != ESP_OK) {
            set_err(c, re, "Space reset failed");
            return false;
        }
    }

    /* Upper limit of the app length: only that much is erased. Unknown: erased while writing. */
    uint32_t bound = 0;
    if (c->total_file_size > hdr->app_file_offset) {
        bound = c->total_file_size - hdr->app_file_offset;
        if (hdr->app_part_size > 0 && hdr->app_part_size < bound) bound = hdr->app_part_size;
#if RLP_HAS_APP_FIX
        if (RLP_BOARD_TUNED && rlp_pref_get(RLP_PREF_APP_MON)) bound += rlp_fix_monitor_room(sizeof(k_monitor_image));
        if (RLP_BOARD_TUNED && rlp_pref_get(RLP_PREF_APP_MON) == RLP_APP_MON_NET) bound += rlp_net_size() + 16U;
#endif
        if (bound > c->app_max) bound = c->app_max;
        /* The file may be longer than the app: do not erase settings that can stay. */
        if (c->plan.own_nvs && bound > RLP_SPACE_NVS_OFFSET) bound = 0;
    }
    if (need_wide) {
        if (!go_wide(c)) {
            set_err(c, ESP_ERR_INVALID_SIZE, "Fits only without data files");
            return false;
        }
    } else if (rlp_update_stage_begin(bound) != ESP_OK) {
        set_err(c, ESP_FAIL, "Stage begin failed");
        return false;
    }
    c->staging = !c->wide;
    c->need_invalidate = true;

    mbedtls_sha256_init(&c->app_sha);
    mbedtls_sha256_starts(&c->app_sha, 0);
    c->app_sha_on = true;

    update_progress(c, 2, c->streamed_bytes, "Writing app...");
    return true;
}

static bool write_app(void *user, uint32_t off, const uint8_t *data, size_t len) {
    inst_ctx_t *c = (inst_ctx_t *)user;
    if (s_cancel) {
        set_err(c, ESP_ERR_INVALID_STATE, "Cancelled");
        return false;
    }
    const bool full = c->app_max == 0 || off > c->app_max || len > c->app_max - off;
    if (full && (!go_wide(c) || off > c->app_max || len > c->app_max - off)) {
        const char *why = c->is_launcher ? "Launcher too big"
                        : !c->wide && rlp_space_can_write() && !rlp_wide_possible() ? "Large app: needs an SD card"
                        : c->app_max < (c->wide ? RLP_WIDE_SPACE : RLP_SPACE_SIZE) ? "Fits only without data files"
                        : "Too big for this board";
        set_err(c, ESP_ERR_INVALID_SIZE, why);
        return false;
    }
    if (!c->wide && c->plan.own_nvs && !c->nvs_touched && align_up_4k(off + (uint32_t)len) > RLP_SPACE_NVS_OFFSET) {
        c->nvs_touched = true;
        rlp_space_nvs_forget();
    }
    if (c->wide ? !write_wide(c, off, data, len) : rlp_update_stage_write(data, (uint32_t)len) != ESP_OK) {
        set_err(c, ESP_FAIL, c->wide ? "Flash or SD write failed" : "Flash write failed");
        return false;
    }
    mbedtls_sha256_update(&c->app_sha, data, len);
    c->app_written += (uint32_t)len;
    return true;
}

static void end_fix(inst_ctx_t *c) {
    free(c->monitor);
    c->monitor = NULL;
    if (!c->fix) return;
    rlp_fix_free(c->fix);
    free(c->fix);
    c->fix = NULL;
}

static bool cb_write_app(void *user, uint32_t off, const uint8_t *data, size_t len) {
    inst_ctx_t *c = (inst_ctx_t *)user;
    const uint8_t rule = off == 0U && !c->is_launcher ? rlp_rule_get(c->name) : 0U;
    if (RLP_BOARD_TUNED && c->has_sig && (rlp_rule_radio(rule, RLP_RULE_WIFI) == RLP_RULE_BLOCK ||
                                          rlp_rule_radio(rule, RLP_RULE_BT) == RLP_RULE_BLOCK)) {
        set_err(c, ESP_ERR_NOT_SUPPORTED, "Signed app: its radio cannot be blocked");
        return false;
    }
    /* A signature covers the original bytes, so signed apps and the launcher stay as they are. */
    if (RLP_BOARD_TUNED && off == 0U && !c->has_sig && !c->is_launcher) {
        end_fix(c);
        c->fix = malloc(sizeof(*c->fix));
        const uint8_t block = (rlp_rule_allows(rule, RLP_RULE_WIFI, rlp_pref_get(RLP_PREF_APP_WIFI) != 0U) ? 0U : RLP_RADIO_WIFI) |
                              (rlp_rule_allows(rule, RLP_RULE_BT, rlp_pref_get(RLP_PREF_APP_BT) != 0U) ? 0U : RLP_RADIO_BT);
        if (c->fix) {
            /* A copy of an installed app was corrected before: turning it again would undo that */
            rlp_fix_init(c->fix, rlp_pref_get(RLP_PREF_TURN_APPS) != 0U && !c->stream.hdr.kept, write_app, c);
            c->fix->no_turn = c->stream.hdr.kept;
            c->fix->block = block;
#if RLP_HAS_APP_FIX
            /* A copy of an installed app stays as it was: with the monitor or without */
            const bool want = rlp_pref_get(RLP_PREF_APP_MON) && !c->stream.hdr.kept;
            if (want) c->monitor = rlp_part_load(RLP_PART_MONITOR);
            c->no_monitor = want && !c->monitor;
            if (c->monitor) {
                c->fix->monitor = c->monitor;
                c->fix->monitor_len = sizeof(k_monitor_image);
                const rlp_config_t *cfg = rlp_cfg_get();
                if (rlp_pref_get(RLP_PREF_APP_TOUCH) &&
                    !rlp_cal_touch(cfg->touch_cal, cfg->touch_invert_x, cfg->touch_invert_y, cfg->touch_swap_xy,
                                   cfg->rotation == 3U, c->fix->touch)) {
                    rlp_log_event(RLP_LOG_WARN, "inst", "No touch in the browser: calibrate the touch first");
                }
                if (rlp_pref_get(RLP_PREF_APP_MON) == RLP_APP_MON_NET && !(block & RLP_RADIO_WIFI)) c->fix->room = rlp_net_size();
            }
#endif
        } else if (block != 0U) {
            set_err(c, ESP_ERR_NO_MEM, "Not enough memory to block the radio");
            return false;
        } else rlp_log_event(RLP_LOG_WARN, "inst", "Not enough memory for display fixes");
    }
    if (!c->fix) return write_app(user, off, data, len);
    if (!rlp_fix_feed(c->fix, data, len)) return false;
    if (!rlp_fix_complete(c->fix)) return true;
    const bool ok = rlp_fix_finish(c->fix);
    if (ok && c->fix->damaged) set_err(c, ESP_ERR_IMAGE_INVALID, "Damaged app image");
    if (c->fix->sized || c->fix->turned) {
        rlp_log_event(RLP_LOG_INFO, "inst", "Display fixes: size %u, turned %u", (unsigned)c->fix->sized, (unsigned)c->fix->turned);
    }
    const bool blocked = rlp_fix_blocked(c->fix);
    if (ok && !c->fix->damaged && !blocked) set_err(c, ESP_ERR_NOT_SUPPORTED, "Cannot block the radio in this app");
    const rlp_mon_t mon = c->fix->mon;
    if (ok && mon == RLP_MON_CONFLICT) set_err(c, ESP_ERR_NOT_SUPPORTED, "Not possible with this app: switch Apps: Monitor off");
    if (mon == RLP_MON_ODD_TABLE) rlp_log_event(RLP_LOG_WARN, "inst", "Installed without the monitor: the app is built in another way");
    c->longer = mon != RLP_MON_NONE;
    if (mon == RLP_MON_ADDED) {
        c->net_at = c->fix->room_at;
        c->net_addr = c->fix->room_addr;
    }
    c->net_missing = c->fix->room > 0U && c->net_at == 0U;
    const bool good = ok && !c->fix->damaged && blocked && mon != RLP_MON_CONFLICT;
    c->radio = (c->fix->wifi ? RLP_INST_RADIO_WIFI : 0U) | (c->fix->bt ? RLP_INST_RADIO_BT : 0U);
    if (c->fix->block & RLP_RADIO_WIFI) c->radio |= (c->radio & RLP_INST_RADIO_WIFI) << 2;
    if (c->fix->block & RLP_RADIO_BT) c->radio |= (c->radio & RLP_INST_RADIO_BT) << 2;
    if (mon == RLP_MON_ADDED) rlp_log_event(RLP_LOG_INFO, "inst", "Monitor added");
    c->sized = c->fix->sized > 0U;
    end_fix(c);
    return good;
}

static bool cb_write_data(void *user, uint8_t index, uint32_t off, const uint8_t *data, size_t len) {
    inst_ctx_t *c = (inst_ctx_t *)user;
    if (s_cancel) {
        set_err(c, ESP_ERR_INVALID_STATE, "Cancelled");
        return false;
    }
    if (!c->have_plan || index >= RLP_SPACE_MAX_DATA || c->plan_of[index] >= c->plan.count) {
        return true;
    }
    index = c->plan_of[index];
    const esp_partition_t *reg = rlp_space_region();
    if (!reg) {
        set_err(c, ESP_ERR_NOT_FOUND, "App space missing");
        return false;
    }
    const rlp_space_data_t *d = &c->plan.data[index];
    if (off >= d->size) return true;
    if (len > d->size - off) len = d->size - off;

    uint32_t need_end = align_up_4k(off + (uint32_t)len);
    if (need_end > d->size) need_end = d->size;
    if (need_end > c->data_erased_to[index]) {
        need_end = erase_ahead(d->offset + need_end, d->offset + d->size) - d->offset;
        uint32_t er_off = c->data_erased_to[index];
        uint32_t er_len = need_end - er_off;
        if (esp_partition_erase_range(reg, d->offset + er_off, er_len) != ESP_OK) {
            set_err(c, ESP_FAIL, "Data erase failed");
            return false;
        }
        c->data_erased_to[index] = need_end;
    }

    if (esp_partition_write(reg, d->offset + off, data, len) != ESP_OK) {
        set_err(c, ESP_FAIL, "Data write failed");
        return false;
    }
    if (!c->data_sha_on[index]) {
        mbedtls_sha256_init(&c->data_sha[index]);
        mbedtls_sha256_starts(&c->data_sha[index], 0);
        c->data_sha_on[index] = true;
    }
    mbedtls_sha256_update(&c->data_sha[index], data, len);
    c->data_written[index] += (uint32_t)len;
    if (!c->data_non_ff[index] && has_non_ff(data, len)) {
        c->data_non_ff[index] = true;
    }
    return true;
}

static bool verify_data_readback(inst_ctx_t *c, uint8_t *buf) {
    const esp_partition_t *reg = rlp_space_region();
    if (!reg) return false;
    for (uint8_t i = 0; i < c->plan.count; ++i) {
        if (!c->data_sha_on[i] || c->data_written[i] == 0) continue;
        mbedtls_sha256_finish(&c->data_sha[i], c->data_digest[i]);
        mbedtls_sha256_free(&c->data_sha[i]);
        c->data_sha_on[i] = false;

        mbedtls_sha256_context vsha;
        mbedtls_sha256_init(&vsha);
        mbedtls_sha256_starts(&vsha, 0);
        uint32_t off = 0;
        while (off < c->data_written[i]) {
            if (s_cancel) {
                mbedtls_sha256_free(&vsha);
                set_err(c, ESP_ERR_INVALID_STATE, "Cancelled");
                return false;
            }
            uint32_t n = c->data_written[i] - off;
            if (n > RLP_INST_CHUNK_SZ) n = RLP_INST_CHUNK_SZ;
            if (esp_partition_read(reg, c->plan.data[i].offset + off, buf, n) != ESP_OK) {
                mbedtls_sha256_free(&vsha);
                set_err(c, ESP_FAIL, "Data readback failed");
                return false;
            }
            mbedtls_sha256_update(&vsha, buf, n);
            off += n;
        }
        uint8_t check[32];
        mbedtls_sha256_finish(&vsha, check);
        mbedtls_sha256_free(&vsha);
        if (memcmp(check, c->data_digest[i], 32) != 0) {
            set_err(c, ESP_ERR_INVALID_CRC, "Data verify mismatch");
            return false;
        }
    }
    return true;
}

/* No bytes of the previous app may stay in a data partition: file systems would trip over them.
 * Parts with content keep their order at the end; dropped empty parts only shift the indexes. */
static bool erase_data_rest(inst_ctx_t *c, const rlp_space_plan_t *fin) {
    const esp_partition_t *reg = rlp_space_region();
    if (!reg) return true;
    uint8_t shift = (uint8_t)(c->plan.count - fin->count);
    for (uint8_t i = 0; i < fin->count; ++i) {
        const rlp_space_data_t *d = &fin->data[i];
        uint32_t from = d->has_content ? c->data_erased_to[i + shift] : 0U;
        while (from < d->size) {
            uint32_t n = d->size - from;
            uint32_t step = 0x10000U - ((d->offset + from) & 0xFFFFU);
            if (n > step) n = step;
            if (esp_partition_erase_range(reg, d->offset + from, n) != ESP_OK) {
                set_err(c, ESP_FAIL, "Data erase failed");
                return false;
            }
            from += n;
            vTaskDelay(1);
        }
    }
    for (uint8_t i = 0; i < fin->count; ++i) c->data_non_ff[i] = c->data_non_ff[i + shift];
    return true;
}

/* ESP_ERR_NOT_FOUND: nothing to save (no app data, no card, or the option is off). */
esp_err_t rlp_inst_save_old_data(void) {
    char old_name[RLP_INST_NAME_MAX + 1U] = {0};
    rlp_space_plan_t old_plan;
    rlp_space_current(&old_plan);
    if (!rlp_space_supported() || (old_plan.count == 0 && !old_plan.own_nvs) || !rlp_pref_get(RLP_PREF_KEEP_DATA) ||
        !rlp_storage_sd_available() || !rlp_inst_app_name(old_name, sizeof(old_name))) {
        return ESP_ERR_NOT_FOUND;
    }
    char bmsg[48] = {0};
    esp_err_t err = rlp_data_backup_sync(old_name, &old_plan, false, bmsg, sizeof(bmsg));
    if (err != ESP_OK) {
        rlp_log_event(RLP_LOG_WARN, "inst", "Old data backup failed for %s: %s", old_name, esp_err_to_name(err));
        return err == ESP_ERR_NOT_FOUND ? ESP_FAIL : err;
    }
    return ESP_OK;
}

/* File to install again after a launcher update: known since the start, or since a job in this session. */
static volatile enum { AGAIN_NONE = 0, AGAIN_OLD, AGAIN_NEW } s_again;

static void set_again(const char *path) {
    nvs_handle_t h = 0;
    if (nvs_open(RLP_INST_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (!path) {
        nvs_erase_key(h, RLP_INST_NVS_AGAIN);
        s_again = AGAIN_NONE;
    } else if (nvs_set_str(h, RLP_INST_NVS_AGAIN, path) == ESP_OK) {
        s_again = AGAIN_NEW;
    }
    nvs_commit(h);
    nvs_close(h);
}

static void put_le32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

static void part_entry(uint8_t *e, uint8_t type, uint8_t sub, uint32_t off, uint32_t size, const char *label) {
    memset(e, 0, 32);
    e[0] = 0xAAU;
    e[1] = 0x50U;
    e[2] = type;
    e[3] = sub;
    put_le32(e + 4, off);
    put_le32(e + 8, size);
    memcpy(e + 12, label, strnlen(label, 16));
}

/* Part of the file that holds the installed app: empty space, partition table, app. The first part of
 * a large app is on the card. */
static bool kept_block(const rlp_space_plan_t *plan, FILE *head, uint32_t head_len, uint32_t app_len, uint32_t at,
                       uint8_t *buf, uint32_t n) {
    if (at < RLP_KEPT_APP_AT) {
        memset(buf, 0xFF, n);
        if (at != RLP_KEPT_TABLE_AT) return true;
        uint32_t next = align_up_4k(app_len);
        part_entry(buf, 0U, 0U, RLP_KEPT_APP_AT, next, RLP_STR_KEPT_LABEL);
        next += RLP_KEPT_APP_AT;
        for (uint8_t i = 0; i < plan->count; ++i) {
            part_entry(buf + 32U * (i + 1U), 1U, plan->data[i].subtype, next, plan->data[i].size, plan->data[i].label);
            next += plan->data[i].size;
        }
        return true;
    }
    at -= RLP_KEPT_APP_AT;
    if (at < head_len) {
        return fseek(head, (long)at, SEEK_SET) == 0 && fread(buf, 1, n, head) == n;
    }
    return esp_partition_read(rlp_space_region(), at - head_len, buf, n) == ESP_OK;
}

/* Writes the installed app to /firmware. Its data are not in this file but in its own backup. */
static esp_err_t write_kept(char out[RLP_FW_PATH_MAX]) {
    char name[RLP_INST_NAME_MAX + 1U], tag[RLP_INST_NAME_MAX + 1U], tmp[RLP_FW_PATH_MAX + 8U];
    rlp_space_plan_t plan;
    ldr_desc_t big;
    rlp_inst_origin_t org = { 0 };
    if (!rlp_space_supported() || !rlp_inst_app_name(name, sizeof(name))) return ESP_ERR_NOT_SUPPORTED;
    rlp_inst_app_origin(&org);
    rlp_space_current(&plan);
    const bool wide = rlp_wide_app(&big);
    const uint32_t app_len = wide ? big.app_len : rlp_update_get_status()->alt_used_bytes;
    const uint32_t head_len = wide ? big.head_len : 0U;
    const uint32_t total = RLP_KEPT_APP_AT + app_len;
    if (app_len == 0U || (plan.wide && !wide)) return ESP_ERR_INVALID_STATE;
    if (!rlp_fw_has_room(total + 0x10000U)) return ESP_ERR_NO_MEM;
    /* A name of its own: a file of the user is never replaced */
    snprintf(tag, sizeof(tag), "%.50s-kept", name);
    rlp_fw_pick_path(tag, org.fid, out);
    snprintf(tmp, sizeof(tmp), "%s.part", out);

    uint8_t *buf = malloc(2U * RLP_KEPT_BLOCK);
    FILE *head = head_len > 0U ? rlp_open_fast(RLP_WIDE_APP_PATH) : NULL;
    FILE *f = buf && (head || head_len == 0U) ? fopen(tmp, "wb") : NULL;
    bool ok = f != NULL;
    /* Written, then read again and compared: the original is erased next */
    for (int pass = 0; ok && pass < 2; ++pass) {
        for (uint32_t at = 0U; ok && at < total;) {
            uint32_t n = total - at < RLP_KEPT_BLOCK ? total - at : RLP_KEPT_BLOCK;
            const uint32_t edge = RLP_KEPT_APP_AT + head_len;
            if (at < edge && n > edge - at) n = edge - at;
            ok = kept_block(&plan, head, head_len, app_len, at, buf, n) &&
                 (pass == 0 ? fwrite(buf, 1, n, f) == n
                            : fread(buf + RLP_KEPT_BLOCK, 1, n, f) == n && memcmp(buf, buf + RLP_KEPT_BLOCK, n) == 0);
            at += n;
            vTaskDelay(1);
        }
        if (f && fclose(f) != 0) ok = false;
        f = ok && pass == 0 ? rlp_open_fast(tmp) : NULL;
        if (pass == 0 && !f) ok = false;
    }
    if (head) fclose(head);
    free(buf);
    if (ok) ok = rlp_fw_rename_over(tmp, out);
    if (!ok) {
        unlink(tmp);
        return ESP_FAIL;
    }
    rlp_fw_write_src(out, name, &org, NULL);
    rlp_sd_fw_note_installed(true);
    return ESP_OK;
}

esp_err_t rlp_inst_keep_app(void) {
    char name[RLP_INST_NAME_MAX + 1U], path[RLP_FW_PATH_MAX];
    if (!rlp_storage_sd_available() || !rlp_inst_app_name(name, sizeof(name))) return ESP_OK;
    esp_err_t err = ESP_OK;
    const bool there = rlp_sd_fw_find_installed(path, sizeof(path));
    if (!there) err = write_kept(path);
    rlp_log_event(err == ESP_OK ? RLP_LOG_INFO : RLP_LOG_WARN, "inst", "%s on the card: %s", name,
                  there ? "yes" : err == ESP_OK ? "saved now" : esp_err_to_name(err));
    if (err == ESP_OK) set_again(path);
    return err;
}

void rlp_inst_bring_back(void) {
    const rlp_ota_status_t *ota = rlp_update_get_status();
    if (s_again == AGAIN_NONE || ota->pending_verify || (ota->home_layout && ota->running_in_ota1) ||
        rlp_update_get_active_op() != RLP_FLASH_OP_NONE || !rlp_storage_sd_available()) {
        return;
    }
    /* The app is still there, or the new launcher waits for the restart */
    if (s_again == AGAIN_NEW && ota->alt_img_valid) return;
    char path[RLP_FW_PATH_MAX], name[RLP_INST_NAME_MAX + 1U];
    size_t len = sizeof(path);
    nvs_handle_t h = 0;
    if (nvs_open(RLP_INST_NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    const bool ok = nvs_get_str(h, RLP_INST_NVS_AGAIN, path, &len) == ESP_OK;
    nvs_close(h);
    /* Forgotten first: an app that breaks the installer must not come back at every start */
    set_again(NULL);
    if (!ok || rlp_inst_app_name(name, sizeof(name))) return;
    const esp_err_t err = rlp_inst_start_sd(path, 0U);
    rlp_log_event(err == ESP_OK ? RLP_LOG_INFO : RLP_LOG_WARN, "inst", "App back after the update: %s", esp_err_to_name(err));
}

/* An empty origin (file, upload, web address) removes the one of the previous app. */
static void save_origin(const rlp_inst_origin_t *o, uint8_t radio) {
    nvs_handle_t h = 0;
    if (nvs_open(RLP_INST_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (o->fid[0]) nvs_set_blob(h, RLP_INST_NVS_ORIGIN, o, sizeof(*o));
    else nvs_erase_key(h, RLP_INST_NVS_ORIGIN);
    nvs_set_u8(h, RLP_INST_NVS_RADIO, radio);
    nvs_commit(h);
    nvs_close(h);
}

uint8_t rlp_inst_app_radio(void) {
    nvs_handle_t h = 0;
    uint8_t v = 0;
    if (nvs_open(RLP_INST_NVS_NS, NVS_READONLY, &h) != ESP_OK) return 0U;
    if (nvs_get_u8(h, RLP_INST_NVS_RADIO, &v) != ESP_OK) v = 0U;
    nvs_close(h);
    return v;
}

bool rlp_inst_app_origin(rlp_inst_origin_t *out) {
    char name[RLP_INST_NAME_MAX + 1U];
    if (!out || !rlp_inst_app_name(name, sizeof(name))) return false;
    nvs_handle_t h = 0;
    if (nvs_open(RLP_INST_NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = sizeof(*out);
    esp_err_t err = nvs_get_blob(h, RLP_INST_NVS_ORIGIN, out, &len);
    nvs_close(h);
    if (err != ESP_OK || len != sizeof(*out)) return false;
    out->fid[sizeof(out->fid) - 1U] = '\0';
    out->version[sizeof(out->version) - 1U] = '\0';
    out->date[sizeof(out->date) - 1U] = '\0';
    return out->fid[0] != '\0';
}

#if RLP_HAS_APP_FIX
typedef struct { const esp_partition_t *reg; uint32_t base; uint8_t *page; } cal_flash_t;

static bool cal_read(void *user, uint32_t off, void *buf, size_t len) {
    const cal_flash_t *f = user;
    return esp_partition_read(f->reg, f->base + off, buf, len) == ESP_OK;
}

/* Small changes in a page that is in use: read it, erase it, write it back */
static bool cal_write(void *user, uint32_t off, const void *buf, size_t len) {
    const cal_flash_t *f = user;
    const uint8_t *src = buf;
    while (len > 0U) {
        const uint32_t at = off % 4096U, page = f->base + off - at;
        const size_t n = len < 4096U - at ? len : 4096U - at;
        if (esp_partition_read(f->reg, page, f->page, 4096U) != ESP_OK) return false;
        if (memcmp(f->page + at, src, n) != 0) {
            memcpy(f->page + at, src, n);
            if (esp_partition_erase_range(f->reg, page, 4096U) != ESP_OK ||
                esp_partition_write(f->reg, page, f->page, 4096U) != ESP_OK) return false;
        }
        off += (uint32_t)n;
        src += n;
        len -= n;
    }
    return true;
}

/* Not fatal: without it the app works, but taps near the edges miss. */
static void give_calibration(const inst_ctx_t *c) {
    const rlp_config_t *cfg = rlp_cfg_get();
    if (c->has_sig || c->is_launcher || strcmp(c->app_desc_name, "Tactility") != 0 ||
        strncmp(c->app_version, "0.7.", 4) != 0 || !cfg->touch_cal_valid || !cfg->touch_swap_xy) return;
    char text[96];
    const size_t len = rlp_cal_text(cfg->touch_cal, text, sizeof(text));
    cal_flash_t f = { .reg = rlp_space_region(), .page = malloc(4096U) };
    rlp_cal_err_t err = RLP_CAL_NOT_FAT;
    for (uint8_t i = 0; f.reg && f.page && len > 0U && err == RLP_CAL_NOT_FAT && i < c->plan.count; ++i) {
        if (c->plan.data[i].subtype != ESP_PARTITION_SUBTYPE_DATA_FAT) continue;
        f.base = c->plan.data[i].offset;
        const rlp_cal_io_t io = { cal_read, cal_write, &f, c->plan.data[i].size };
        err = rlp_cal_add(&io, text, len);
    }
    free(f.page);
    rlp_log_event(err == RLP_CAL_OK || err == RLP_CAL_EXISTS ? RLP_LOG_INFO : RLP_LOG_WARN, "inst",
                  "Touch calibration for the app: %d", (int)err);
}
#endif

static bool cb_done(void *user, uint32_t app_len, const uint32_t data_len[RLP_SPACE_MAX_DATA]) {
    (void)data_len;
    inst_ctx_t *c = (inst_ctx_t *)user;
    const rlp_ota_status_t *ota = rlp_update_get_status();

    if (c->longer) app_len = c->app_written;
    c->app_len = app_len;
    if (app_len < RLP_STR_HDR_MIN_LEN || app_len != c->app_written) {
        set_err(c, ESP_ERR_IMAGE_INVALID, "Damaged app image");
        return false;
    }
    if (c->is_launcher && app_len > ota->max_launcher_bytes) {
        set_err(c, ESP_ERR_INVALID_SIZE, "Launcher too big");
        return false;
    }

    /* Compute final app space plan against the real app length (applied after verify). */
    rlp_space_plan_t final_plan;
    memset(&final_plan, 0, sizeof(final_plan));
    final_plan.own_nvs = c->plan.own_nvs;
    final_plan.wide = c->wide;
    if (!c->is_launcher && rlp_space_supported()) {
        if (c->have_plan) {
            final_plan = c->plan;
            rlp_space_err_t pe = rlp_space_plan(app_len, &final_plan);
            if (pe != RLP_SPACE_OK) {
                set_err(c, ESP_ERR_INVALID_SIZE,
                        pe == RLP_SPACE_DATA_TOO_BIG
                            ? "Fits only without data files"
                            : "App too large for flash");
                return false;
            }
        } else if (rlp_space_plan(app_len, &final_plan) != RLP_SPACE_OK) {
            set_err(c, ESP_ERR_INVALID_SIZE, "App too large for flash");
            return false;
        }
    }

    if (c->app_sha_on) {
        mbedtls_sha256_finish(&c->app_sha, c->app_digest);
        mbedtls_sha256_free(&c->app_sha);
        c->app_sha_on = false;
    }

    uint8_t *buf = (uint8_t *)malloc(RLP_INST_CHUNK_SZ);
    if (!buf) {
        set_err(c, ESP_ERR_NO_MEM, "Out of memory");
        return false;
    }

    if (c->wide) {
        bool closed = fclose(c->head_fp) == 0;
        c->head_fp = rlp_open_fast(RLP_WIDE_APP_PATH);
        if (!closed || !c->head_fp) {
            free(buf);
            set_err(c, ESP_FAIL, "SD write failed");
            return false;
        }
    }

    /* Read back app bytes and verify hash matches what was streamed. */
    update_progress(c, 90, c->streamed_bytes, "Verifying flash...");
    mbedtls_sha256_context vsha;
    mbedtls_sha256_init(&vsha);
    mbedtls_sha256_starts(&vsha, 0);
    uint32_t off = 0;
    while (off < app_len) {
        if (s_cancel) {
            mbedtls_sha256_free(&vsha);
            free(buf);
            set_err(c, ESP_ERR_INVALID_STATE, "Cancelled");
            return false;
        }
        uint32_t n = app_len - off;
        if (n > RLP_INST_CHUNK_SZ) n = RLP_INST_CHUNK_SZ;
        /* The image ends with its own hash. The staging functions check it, here it is done by hand. */
        if (c->wide && off < RLP_WIDE_HEAD && n > RLP_WIDE_HEAD - off) n = RLP_WIDE_HEAD - off;
        const bool own_hash = c->wide && c->hash_appended && app_len > 32U &&
                              (app_len <= RLP_WIDE_HEAD || app_len >= RLP_WIDE_HEAD + 32U);
        if (own_hash && off < app_len - 32U && n > app_len - 32U - off) n = app_len - 32U - off;
        if (!read_back(c, off, buf, n)) {
            mbedtls_sha256_free(&vsha);
            free(buf);
            set_err(c, ESP_FAIL, "Flash readback failed");
            return false;
        }
        if (c->wide && (off == RLP_WIDE_HEAD || (own_hash && off == app_len - 32U))) {
            uint8_t so_far[32];
            mbedtls_sha256_context part;
            mbedtls_sha256_init(&part);
            mbedtls_sha256_clone(&part, &vsha);
            mbedtls_sha256_finish(&part, so_far);
            mbedtls_sha256_free(&part);
            if (off == RLP_WIDE_HEAD) memcpy(c->head_digest, so_far, sizeof(so_far));
            if (own_hash && off == app_len - 32U && memcmp(so_far, buf, sizeof(so_far)) != 0) {
                mbedtls_sha256_free(&vsha);
                free(buf);
                set_err(c, ESP_ERR_IMAGE_INVALID, "Damaged app image");
                return false;
            }
        }
        mbedtls_sha256_update(&vsha, buf, n);
        off += n;
        uint8_t pct = (uint8_t)(90U + (((uint64_t)off * 7ULL) / app_len));
        if (pct != c->last_pct) update_progress(c, pct, c->streamed_bytes, "Verifying flash...");
    }
    uint8_t flash_digest[32];
    mbedtls_sha256_finish(&vsha, flash_digest);
    mbedtls_sha256_free(&vsha);

    if (c->wide && app_len <= RLP_WIDE_HEAD) memcpy(c->head_digest, flash_digest, sizeof(flash_digest));

    if (memcmp(flash_digest, c->app_digest, 32) != 0) {
        free(buf);
        set_err(c, ESP_ERR_INVALID_CRC, "App flash verify mismatch");
        return false;
    }

    if (c->have_plan && !verify_data_readback(c, buf)) {
        free(buf);
        return false;
    }
    free(buf);

    rlp_sd_sig_result_t sig_res = RLP_SD_SIG_OK;
    if (c->has_sig) {
        sig_res = map_sig(rlp_crypto_verify_ecdsa(flash_digest, c->sig_buf, c->sig_len));
    }
    bool unsigned_ok = rlp_sec_get_allow_unsigned_apps();
    rlp_sd_install_decision_t dec = rlp_sd_fw_decide_install(c->has_sig, sig_res, unsigned_ok);
    if (!rlp_sd_fw_decision_allows(dec)) {
        set_err(c, ESP_ERR_NOT_ALLOWED, rlp_sd_fw_decision_str(dec));
        return false;
    }

    /* The whole app is in flash and right: now the module can look for its place. The staging functions check
     * the changed image once more. The two parts of a large app are not in one piece. */
    if (c->net_at != 0U) {
        const esp_err_t ne = c->wide ? ESP_ERR_NOT_SUPPORTED
                                     : rlp_net_add(esp_ota_get_next_update_partition(NULL), app_len, c->net_at, c->net_addr);
        c->net_missing = ne == ESP_ERR_NOT_SUPPORTED;
        if (ne != ESP_OK && !c->net_missing) {
            set_err(c, ne, "Flash write failed");
            return false;
        }
        rlp_log_event(RLP_LOG_INFO, "inst", c->net_missing ? "No picture over Wi-Fi in this app, only over USB" : "Picture over Wi-Fi added");
    }

    /* Apply partition table before clearing the dirty mark in stage_finish_no_switch. */
    if (!c->is_launcher && rlp_space_supported()) {
        if (!erase_data_rest(c, &final_plan)) return false;
        c->plan = final_plan;
        esp_err_t ae = rlp_space_apply(&c->plan);
        if (ae != ESP_OK) {
            set_err(c, ae, "Partition table update failed");
            return false;
        }
    }

    esp_err_t ferr;
    if (c->wide) {
        update_progress(c, 97, c->streamed_bytes, "Copying " RLP_BRAND_NAME " to the SD card...");
        ldr_desc_t big;
        memset(&big, 0, sizeof(big));
        big.app_len = app_len;
        big.head_len = app_len < RLP_WIDE_HEAD ? app_len : RLP_WIDE_HEAD;
        memcpy(big.head_sha, c->head_digest, sizeof(big.head_sha));
        snprintf(big.app_name, sizeof(big.app_name), "%.31s", c->app_desc_name);
        snprintf(big.app_version, sizeof(big.app_version), "%.31s", c->app_version);
        fclose(c->head_fp);
        c->head_fp = NULL;
        ferr = rlp_wide_finish(&big);
        if (ferr == ESP_OK) ferr = rlp_update_stage_finish_wide();
    } else {
        ferr = rlp_update_stage_finish_no_switch();
    }
    c->staging = false;
    if (ferr != ESP_OK) {
        set_err(c, ferr, "Image verification failed");
        return false;
    }
    c->need_invalidate = false;

    const char *save_name = c->name[0] ? c->name : c->app_desc_name;
    bool restored = false;
    if (!c->is_launcher && rlp_space_supported()) {
        if (!c->plan.own_nvs) {
            rlp_space_nvs_forget();
        } else if (c->nvs_touched || c->wide || c->was_wide || !rlp_pref_get(RLP_PREF_KEEP_DATA) || !rlp_space_nvs_is_of(save_name)) {
            esp_err_t ne = rlp_space_nvs_clear(save_name);
            if (ne != ESP_OK) {
                c->need_invalidate = true;
                set_err(c, ne, "Settings area erase failed");
                return false;
            }
            restored = rlp_pref_get(RLP_PREF_KEEP_DATA) && rlp_data_restore_nvs_sync(save_name) == ESP_OK;
        }
    }
    if (!c->is_launcher) {
        rlp_sec_set_last_app_name(save_name);
        save_origin(&c->origin, c->radio);
    } else {
        rlp_sec_clear_last_app_name();
    }

    char app_id[RLP_FML_SRC_APP_LEN + 1U];
    rlp_fml_src_app_hex(c->stream.hdr.elf_sha256, flash_digest, app_id);
    bool saved_wins = (c->src == RLP_INST_SRC_SD && c->sd_app_id[0] != '\0' &&
                       app_id[0] != '\0' && strcmp(c->sd_app_id, app_id) == 0);
    if (!c->is_launcher && rlp_space_supported() && c->plan.count > 0 &&
        rlp_pref_get(RLP_PREF_KEEP_DATA) && rlp_storage_sd_available()) {
        bool any_shipped = false;
        for (uint8_t i = 0; i < c->plan.count; ++i) {
            if (c->data_non_ff[i]) any_shipped = true;
        }
        if ((!any_shipped || saved_wins) && rlp_data_has_backup_for(save_name, &c->plan)) {
            update_progress(c, 98, c->streamed_bytes, "Restoring saved data...");
            uint8_t rc = 0;
            char rmsg[48] = {0};
            if (rlp_data_restore_sync(save_name, &c->plan, false, &rc, rmsg, sizeof(rmsg)) == ESP_OK &&
                rc > 0) {
                restored = true;
            }
        }
    }

#if RLP_HAS_APP_FIX
    if (RLP_BOARD_TUNED) give_calibration(c);
#endif

    if (!c->is_launcher) {
        save_copy_finish(c);
        const char *sd_file = (c->src == RLP_INST_SRC_SD) ? c->path
                            : (c->save_dst[0] && !c->save_failed) ? c->save_dst
                            : NULL;
        if (sd_file) rlp_fw_write_src(sd_file, save_name, &c->origin, app_id);
        rlp_sd_fw_note_installed(sd_file != NULL);
    }

    const char *sig_tag = (dec == RLP_SD_ALLOW_SIGNED) ? "SIGNED" : "UNSIGNED";
    if (restored) {
        snprintf(c->msg, sizeof(c->msg), "Installed (%s); data restored", sig_tag);
    } else if (!c->is_launcher && rlp_pref_get(RLP_PREF_KEEP_DATA) && rlp_data_closed(save_name, &c->plan)) {
        snprintf(c->msg, sizeof(c->msg), "Installed (%s); enter the key, then Restore data", sig_tag);
    } else if (c->old_data_saved) {
        snprintf(c->msg, sizeof(c->msg), "Installed (%s); old data saved", sig_tag);
    } else {
        snprintf(c->msg, sizeof(c->msg), "Installed (%s)%s", sig_tag, c->sized ? "; picture corrected" : "");
    }
    if (c->radio >= RLP_INST_RADIO_NO_WIFI) {
        snprintf(c->msg, sizeof(c->msg), "Installed (%s); %s blocked", sig_tag,
                 (c->radio & RLP_INST_RADIO_NO_BT) == 0U ? "Wi-Fi" : (c->radio & RLP_INST_RADIO_NO_WIFI) == 0U ? "Bluetooth" : "radio");
    }
    if (c->net_missing) {
        const size_t ml = strlen(c->msg);
        snprintf(c->msg + ml, sizeof(c->msg) - ml, "; screen only over USB");
    }
    if (c->no_monitor) {
        const size_t ml = strlen(c->msg);
        snprintf(c->msg + ml, sizeof(c->msg) - ml, "; monitor missing on SD card");
    }
    if (c->save_failed) {
        size_t ml = strlen(c->msg);
        if (ml + 1U < sizeof(c->msg)) {
            snprintf(c->msg + ml, sizeof(c->msg) - ml, "; SD copy failed");
        }
    }

    char hist[128];
    const char *src_tag = (c->src == RLP_INST_SRC_SD) ? "SD"
                        : (c->src == RLP_INST_SRC_URL) ? "URL" : "WEB";
    snprintf(hist, sizeof(hist), "OK %s %.32s %luB sig=%s",
             src_tag, save_name, (unsigned long)app_len, sig_tag);
    rlp_update_record_history(hist);

    c->verified_ok = true;
    c->err = ESP_OK;
    return true;
}

static const rlp_str_cbs_t kStreamCbs = {
    .on_header = cb_header,
    .on_write_app = cb_write_app,
    .on_write_data = cb_write_data,
    .on_done = cb_done,
};

static void finish_job(inst_ctx_t *c, bool start_after) {
    free_sha_contexts(c);
    if (c->save_fp) {
        fclose(c->save_fp);
        c->save_fp = NULL;
    }
    if (c->save_tmp[0]) {
        unlink(c->save_tmp);
        c->save_tmp[0] = '\0';
    }
    if (c->staging) {
        rlp_update_stage_abort();
        c->staging = false;
        c->need_invalidate = false;
    }
    if (c->head_fp) {
        fclose(c->head_fp);
        c->head_fp = NULL;
    }
    if (c->need_invalidate) {
        rlp_update_invalidate_alt_slot();
        c->need_invalidate = false;
        if (c->wide) {
            unlink(RLP_WIDE_APP_PATH);
            rlp_space_reset();
        }
    }

    esp_err_t final_err = c->verified_ok ? ESP_OK : (c->err != ESP_OK ? c->err : ESP_FAIL);
    char final_msg[80];
    snprintf(final_msg, sizeof(final_msg), "%.79s",
             c->msg[0] ? c->msg : (final_err == ESP_OK ? "Installed" : "Install failed"));

    if (final_err == ESP_OK && start_after) {
        if (s_lock) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
            xSemaphoreGive(s_lock);
        }
        esp_err_t serr = rlp_update_start_other_slot();
        final_err = serr;
        snprintf(final_msg, sizeof(final_msg), "%s",
                 serr == ESP_OK                ? "Starting..."
                 : serr == ESP_ERR_NOT_SUPPORTED ? "Needs USB bootloader update"
                                               : "Installed; start failed");
        if (s_lock) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_status.busy = false;
            s_status.done_ok = false;
            s_status.pct = 100;
            s_status.last_err = final_err;
            snprintf(s_status.msg, sizeof(s_status.msg), "%.79s", final_msg);
            xSemaphoreGive(s_lock);
        }
    } else if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.busy = false;
        s_status.done_ok = (final_err == ESP_OK);
        s_status.pct = (final_err == ESP_OK) ? 100 : c->last_pct;
        s_status.last_err = final_err;
        snprintf(s_status.msg, sizeof(s_status.msg), "%.79s", final_msg);
        rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
        xSemaphoreGive(s_lock);
    }

    rlp_log_event(final_err == ESP_OK ? RLP_LOG_INFO : RLP_LOG_WARN, "inst",
                  "Install %.32s: %s", c->name[0] ? c->name : "?", final_msg);
    end_fix(c);
    free(c);
}

static bool read_sig_sidecar(inst_ctx_t *c) {
    char sig_path[216];
    int n = snprintf(sig_path, sizeof(sig_path), "%s.sig", c->path);
    if (n <= 0 || (size_t)n >= sizeof(sig_path)) return true;
    struct stat sst;
    if (stat(sig_path, &sst) != 0) {
        c->has_sig = false;
        return true;
    }
    c->has_sig = true;
    if (!S_ISREG(sst.st_mode) || sst.st_size <= 0 || sst.st_size > (off_t)RLP_SD_FW_SIG_MAX) {
        set_err(c, ESP_ERR_INVALID_SIZE, "Bad .sig file size");
        return false;
    }
    FILE *sf = fopen(sig_path, "rb");
    if (!sf) {
        set_err(c, ESP_FAIL, "Cannot open .sig file");
        return false;
    }
    size_t want = (size_t)sst.st_size;
    size_t got = fread(c->sig_buf, 1, want, sf);
    int extra = fgetc(sf);
    bool io_err = (ferror(sf) != 0);
    fclose(sf);
    if (io_err || got != want || extra != EOF) {
        set_err(c, ESP_FAIL, "Short or changed .sig file");
        return false;
    }
    c->sig_len = got;
    return true;
}

static bool is_cancelled(void *user) {
    (void)user;
    return s_cancel;
}

static void sd_task(void *arg) {
    inst_ctx_t *c = (inst_ctx_t *)arg;
    struct stat st;
    rlp_dl_suspend();
    rlp_parts_ensure(is_cancelled, NULL); /* If the install needs a part and there is none, it says so */
    if (stat(c->path, &st) != 0 || !S_ISREG(st.st_mode)) {
        set_err(c, ESP_ERR_NOT_FOUND, "File not found");
        finish_job(c, false);
        vTaskDelete(NULL);
        return;
    }
    if (st.st_size <= 0 || (uint64_t)st.st_size > (uint64_t)LONG_MAX) {
        set_err(c, ESP_ERR_INVALID_SIZE, "Invalid file size");
        finish_job(c, false);
        vTaskDelete(NULL);
        return;
    }
    c->total_file_size = (uint32_t)st.st_size;

    if (!read_sig_sidecar(c)) {
        finish_job(c, false);
        vTaskDelete(NULL);
        return;
    }
    if (!c->has_sig && !rlp_sec_get_allow_unsigned_apps()) {
        set_err(c, ESP_ERR_NOT_ALLOWED, "Unsigned apps disabled");
        finish_job(c, false);
        vTaskDelete(NULL);
        return;
    }

    read_src_sidecar(c);

    FILE *f = rlp_open_fast(c->path);
    if (!f) {
        set_err(c, ESP_FAIL, "Cannot open firmware file");
        finish_job(c, false);
        vTaskDelete(NULL);
        return;
    }
    uint8_t *chunk = (uint8_t *)malloc(RLP_INST_CHUNK_SZ);
    if (!chunk) {
        fclose(f);
        set_err(c, ESP_ERR_NO_MEM, "Out of memory");
        finish_job(c, false);
        vTaskDelete(NULL);
        return;
    }

    rlp_stream_init(&c->stream, &kStreamCbs, c);
    while (true) {
        if (s_cancel) {
            set_err(c, ESP_ERR_INVALID_STATE, "Cancelled");
            break;
        }
        size_t r = fread(chunk, 1, RLP_INST_CHUNK_SZ, f);
        if (r == 0) {
            if (ferror(f)) set_err(c, ESP_FAIL, "SD read error");
            break;
        }
        rlp_str_err_t se = rlp_stream_feed(&c->stream, chunk, r);
        c->streamed_bytes += (uint32_t)r;
        if (se != RLP_STR_OK) {
            if (c->err == ESP_OK) set_err(c, ESP_ERR_IMAGE_INVALID, rlp_stream_err_str(se));
            break;
        }
        uint8_t pct = (uint8_t)(((uint64_t)c->streamed_bytes * 90ULL) / c->total_file_size);
        if (pct != c->last_pct) update_progress(c, pct, c->streamed_bytes, "Installing app...");
    }
    fclose(f);
    free(chunk);

    if (c->err == ESP_OK) {
        rlp_str_err_t fe = rlp_stream_finish(&c->stream);
        if (fe != RLP_STR_OK && c->err == ESP_OK) {
            set_err(c, ESP_ERR_IMAGE_INVALID, rlp_stream_err_str(fe));
        }
    }

    bool start = (c->flags & RLP_INST_F_START) != 0;
    finish_job(c, start);
    vTaskDelete(NULL);
}

static bool url_should_cancel(void *user) {
    (void)user;
    return s_cancel;
}

static void url_on_status(void *user, int status, uint32_t total_len) {
    inst_ctx_t *c = (inst_ctx_t *)user;
    if (status == 200 && total_len > 0) {
        c->total_file_size = total_len;
        if (s_lock) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_status.total_kb = total_len / 1024U;
            xSemaphoreGive(s_lock);
        }
    }
}

static bool url_on_data(void *user, const uint8_t *data, size_t len) {
    inst_ctx_t *c = (inst_ctx_t *)user;
    if (s_cancel) {
        set_err(c, ESP_ERR_INVALID_STATE, "Cancelled");
        return false;
    }
    save_copy_write(c, data, len);
    rlp_str_err_t se = rlp_stream_feed(&c->stream, data, len);
    if (se != RLP_STR_OK) {
        if (c->err == ESP_OK) set_err(c, ESP_ERR_IMAGE_INVALID, rlp_stream_err_str(se));
        return false;
    }
    c->streamed_bytes += (uint32_t)len;
    if (c->total_file_size > 0) {
        uint8_t pct = (uint8_t)(((uint64_t)c->streamed_bytes * 90ULL) / c->total_file_size);
        if (pct != c->last_pct) {
            update_progress(c, pct, c->streamed_bytes, "Downloading app...");
        }
    } else {
        update_progress(c, 0, c->streamed_bytes, "Downloading app...");
    }
    return true;
}

static void url_task(void *arg) {
    inst_ctx_t *c = (inst_ctx_t *)arg;
    bool web_was_on = rlp_web_is_running();
    if (web_was_on) {
        vTaskDelay(pdMS_TO_TICKS(500)); /* Let the page get its answer */
        rlp_web_stop();
    }

    update_progress(c, 0, 0, "Connecting...");
    rlp_dl_suspend();
    bool online = rlp_net_is_connected();
    if (!online || !rlp_http_ensure_sntp(15000)) {
        set_err(c, ESP_ERR_TIMEOUT, online ? "No time from the internet. Check the connection"
                                           : "No Wi-Fi. Join a network first");
        finish_job(c, false);
        if (web_was_on) rlp_web_start();
        vTaskDelete(NULL);
        return;
    }

    rlp_parts_ensure(is_cancelled, NULL); /* Not later: only one request at a time */
    if (rlp_storage_sd_available() && rlp_pref_get(RLP_PREF_KEEP_APPS)) setup_copy_paths(c);
    rlp_stream_init(&c->stream, &kStreamCbs, c);

    rlp_http_stream_cfg_t hcfg = {
        .url = c->url,
        .timeout_ms = 30000,
        .buf_size = RLP_INST_CHUNK_SZ,
        .max_retries = 5,
        .user = c,
        .on_status = url_on_status,
        .on_data = url_on_data,
        .should_cancel = url_should_cancel,
    };
    rlp_http_stream_res_t hres;
    esp_err_t herr = rlp_http_stream_get(&hcfg, &hres);

    if (herr != ESP_OK) {
        if (c->err == ESP_OK) {
            set_err(c, herr, hres.err[0] ? hres.err : "Download failed");
        }
    } else {
        rlp_str_err_t fe = rlp_stream_finish(&c->stream);
        if (fe != RLP_STR_OK && c->err == ESP_OK) {
            set_err(c, ESP_ERR_IMAGE_INVALID, rlp_stream_err_str(fe));
        }
    }

    bool start = c->verified_ok && (c->flags & RLP_INST_F_START);
    finish_job(c, start);
    if (web_was_on && !start) rlp_web_start();
    vTaskDelete(NULL);
}

static bool preflight_ok(const char **out_msg, esp_err_t *out_err) {
    const rlp_ota_status_t *ota = rlp_update_get_status();
    if (ota->home_layout && ota->running_in_ota1) {
        *out_err = ESP_ERR_INVALID_STATE;
        *out_msg = "Update not finished";
        return false;
    }
    if (ota->pending_verify) {
        *out_err = ESP_ERR_INVALID_STATE;
        *out_msg = "Launcher is PENDING_VERIFY";
        return false;
    }
    return true;
}

static void record_refusal(const char *msg, esp_err_t err) {
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!s_status.busy) {
        s_status.done_ok = false;
        s_status.last_err = err;
        snprintf(s_status.msg, sizeof(s_status.msg), "%.79s", msg);
    }
    xSemaphoreGive(s_lock);
}

void rlp_inst_init(void) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    memset(&s_status, 0, sizeof(s_status));
    s_cancel = false;
    s_push_ctx = NULL;
    nvs_handle_t h = 0;
    size_t len = 0;
    if (nvs_open(RLP_INST_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        s_again = nvs_get_str(h, RLP_INST_NVS_AGAIN, NULL, &len) == ESP_OK ? AGAIN_OLD : AGAIN_NONE;
        nvs_close(h);
    }
}

esp_err_t rlp_inst_start_sd(const char *path, uint8_t flags) {
    if (!s_lock) rlp_inst_init();
    if (!rlp_fml_path_ok(path)) return ESP_ERR_INVALID_ARG;
    if (!rlp_storage_sd_available()) return ESP_ERR_NOT_FOUND;

    const char *why = NULL;
    esp_err_t perr = ESP_OK;
    if (!preflight_ok(&why, &perr)) {
        record_refusal(why, perr);
        return perr;
    }
    if (!rlp_launcher_bkp_yield() || !rlp_update_claim_op(RLP_FLASH_OP_SD_INSTALL)) {
        record_refusal("Busy: other operation active", ESP_ERR_INVALID_STATE);
        return ESP_ERR_INVALID_STATE;
    }

    inst_ctx_t *c = (inst_ctx_t *)calloc(1, sizeof(*c));
    if (!c) {
        rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
        return ESP_ERR_NO_MEM;
    }
    c->src = RLP_INST_SRC_SD;
    c->flags = flags;
    snprintf(c->path, sizeof(c->path), "%.200s", path);
    set_name(c, rlp_fml_basename(path));

    s_cancel = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(&s_status, 0, sizeof(s_status));
    s_status.busy = true;
    s_status.src = RLP_INST_SRC_SD;
    s_status.flags = flags;
    snprintf(s_status.name, sizeof(s_status.name), "%.63s", c->name);
    snprintf(s_status.msg, sizeof(s_status.msg), "Starting...");
    xSemaphoreGive(s_lock);

    if (xTaskCreate(sd_task, "app_inst", RLP_INST_TASK_STK, c, 5, NULL) != pdPASS) {
        end_fix(c);
        free(c);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.busy = false;
        s_status.last_err = ESP_ERR_NO_MEM;
        snprintf(s_status.msg, sizeof(s_status.msg), "Task start err");
        rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
        xSemaphoreGive(s_lock);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t rlp_inst_start_url(const char *url, const char *name, uint8_t flags) {
    return rlp_inst_start_listed(url, name, flags, NULL);
}

esp_err_t rlp_inst_start_listed(const char *url, const char *name, uint8_t flags,
                                const rlp_inst_origin_t *from) {
    if (!s_lock) rlp_inst_init();
    if (!url || strncmp(url, "https://", 8) != 0 || strlen(url) > RLP_INST_URL_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (flags & RLP_INST_F_SAVE_SD) return rlp_dl_add(url, name, from);
    if (!rlp_sec_get_allow_unsigned_apps()) {
        record_refusal("Unsigned apps disabled", ESP_ERR_NOT_ALLOWED);
        return ESP_ERR_NOT_ALLOWED;
    }

    const char *why = NULL;
    esp_err_t perr = ESP_OK;
    if (!preflight_ok(&why, &perr)) {
        record_refusal(why, perr);
        return perr;
    }
    if (!rlp_launcher_bkp_yield() || !rlp_update_claim_op(RLP_FLASH_OP_SD_INSTALL)) {
        record_refusal("Busy: other operation active", ESP_ERR_INVALID_STATE);
        return ESP_ERR_INVALID_STATE;
    }

    inst_ctx_t *c = (inst_ctx_t *)calloc(1, sizeof(*c));
    if (!c) {
        rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
        return ESP_ERR_NO_MEM;
    }
    c->src = RLP_INST_SRC_URL;
    c->flags = flags;
    snprintf(c->url, sizeof(c->url), "%.255s", url);
    set_name(c, (name && name[0]) ? name : "app");
    if (from) c->origin = *from;

    s_cancel = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(&s_status, 0, sizeof(s_status));
    s_status.busy = true;
    s_status.src = RLP_INST_SRC_URL;
    s_status.flags = flags;
    snprintf(s_status.name, sizeof(s_status.name), "%.63s", c->name);
    snprintf(s_status.msg, sizeof(s_status.msg), "Starting download...");
    xSemaphoreGive(s_lock);

    if (xTaskCreate(url_task, "app_url", RLP_INST_URL_STK, c, 5, NULL) != pdPASS) {
        end_fix(c);
        free(c);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.busy = false;
        s_status.last_err = ESP_ERR_NO_MEM;
        snprintf(s_status.msg, sizeof(s_status.msg), "Task start err");
        rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
        xSemaphoreGive(s_lock);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t rlp_inst_push_begin(const char *name, uint32_t total, uint8_t flags) {
    if (!s_lock) rlp_inst_init();
    if (!rlp_sec_get_allow_unsigned_apps()) {
        record_refusal("Unsigned apps disabled", ESP_ERR_NOT_ALLOWED);
        return ESP_ERR_NOT_ALLOWED;
    }
    const char *why = NULL;
    esp_err_t perr = ESP_OK;
    if (!preflight_ok(&why, &perr)) {
        record_refusal(why, perr);
        return perr;
    }
    if (s_push_ctx) return ESP_ERR_INVALID_STATE;
    if (!rlp_launcher_bkp_yield() || !rlp_update_claim_op(RLP_FLASH_OP_SD_INSTALL)) {
        record_refusal("Busy: other operation active", ESP_ERR_INVALID_STATE);
        return ESP_ERR_INVALID_STATE;
    }

    inst_ctx_t *c = (inst_ctx_t *)calloc(1, sizeof(*c));
    if (!c) {
        rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
        return ESP_ERR_NO_MEM;
    }
    c->src = RLP_INST_SRC_UPLOAD;
    c->flags = flags;
    c->total_file_size = total;
    set_name(c, (name && name[0]) ? name : "upload.bin");
    if (rlp_storage_sd_available() && rlp_pref_get(RLP_PREF_KEEP_APPS)) {
        setup_copy_paths(c);
    }
    rlp_stream_init(&c->stream, &kStreamCbs, c);
    s_push_ctx = c;

    s_cancel = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(&s_status, 0, sizeof(s_status));
    s_status.busy = true;
    s_status.src = RLP_INST_SRC_UPLOAD;
    s_status.flags = flags;
    s_status.total_kb = total / 1024U;
    snprintf(s_status.name, sizeof(s_status.name), "%.63s", c->name);
    snprintf(s_status.msg, sizeof(s_status.msg), "Receiving upload...");
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

esp_err_t rlp_inst_push(const void *data, size_t len) {
    inst_ctx_t *c = s_push_ctx;
    if (!c) return ESP_ERR_INVALID_STATE;
    if (len == 0) return ESP_OK;
    if (c->err != ESP_OK) return c->err;
    if (s_cancel) {
        set_err(c, ESP_ERR_INVALID_STATE, "Cancelled");
        return c->err;
    }
    save_copy_write(c, (const uint8_t *)data, len);
    rlp_str_err_t se = rlp_stream_feed(&c->stream, (const uint8_t *)data, len);
    c->streamed_bytes += (uint32_t)len;
    if (se != RLP_STR_OK) {
        if (c->err == ESP_OK) set_err(c, ESP_ERR_IMAGE_INVALID, rlp_stream_err_str(se));
        return c->err;
    }
    if (c->total_file_size > 0) {
        uint8_t pct = (uint8_t)(((uint64_t)c->streamed_bytes * 90ULL) / c->total_file_size);
        if (pct != c->last_pct) update_progress(c, pct, c->streamed_bytes, "Uploading app...");
    } else {
        update_progress(c, 0, c->streamed_bytes, "Uploading app...");
    }
    return ESP_OK;
}

esp_err_t rlp_inst_push_end(bool complete) {
    inst_ctx_t *c = s_push_ctx;
    s_push_ctx = NULL;
    if (!c) return ESP_ERR_INVALID_STATE;
    if (!complete && c->err == ESP_OK) {
        set_err(c, ESP_ERR_INVALID_SIZE, "Upload interrupted");
    }
    if (c->err == ESP_OK) {
        rlp_str_err_t fe = rlp_stream_finish(&c->stream);
        if (fe != RLP_STR_OK && c->err == ESP_OK) {
            set_err(c, ESP_ERR_IMAGE_INVALID, rlp_stream_err_str(fe));
        }
    }
    esp_err_t ret = c->verified_ok ? ESP_OK : (c->err != ESP_OK ? c->err : ESP_FAIL);
    finish_job(c, false); /* The web server answers the browser first, then starts the app */
    return ret;
}

void rlp_inst_cancel(void) {
    s_cancel = true;
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_status.busy) snprintf(s_status.msg, sizeof(s_status.msg), "Cancelling...");
        xSemaphoreGive(s_lock);
    }
}

bool rlp_inst_is_busy(void) {
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool b = s_status.busy;
    xSemaphoreGive(s_lock);
    return b;
}

void rlp_inst_get_status(rlp_inst_status_t *out) {
    if (!out) return;
    if (!s_lock) {
        memset(out, 0, sizeof(*out));
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_lock);
}

bool rlp_inst_app_name(char *out, size_t cap) {
    if (!out || cap < 2) return false;
    out[0] = '\0';
    const rlp_ota_status_t *ota = rlp_update_get_status();
    if (!ota->alt_img_valid || rlp_update_is_launcher_name(ota->alt_name)) return false;
    if (rlp_sec_get_last_app_name(out, cap) && out[0] != '\0') return true;
    snprintf(out, cap, "%.31s", ota->alt_name[0] ? ota->alt_name : "App");
    return true;
}

bool rlp_inst_app_has_monitor(void) {
#if RLP_HAS_APP_FIX
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    esp_image_header_t img;
    if (!part || esp_partition_read(part, 0, &img, sizeof(img)) != ESP_OK || img.magic != ESP_IMAGE_HEADER_MAGIC ||
        img.segment_count > ESP_IMAGE_MAX_SEGMENTS) return false;
    uint32_t at = sizeof(img);
    for (uint8_t i = 0; i < img.segment_count && at < part->size; ++i) {
        struct { esp_image_segment_header_t head; char mark[8]; } seg;
        if (esp_partition_read(part, at, &seg, sizeof(seg)) != ESP_OK) return false;
        if (memcmp(seg.mark, "SEERMON1", sizeof(seg.mark)) == 0) return true; /* Any version of it */
        if (seg.head.data_len > part->size) return false;
        at += sizeof(seg.head) + seg.head.data_len;
    }
#endif
    return false;
}

esp_err_t rlp_inst_remove_app(void) {
    if (!s_lock) rlp_inst_init();
    if (!rlp_launcher_bkp_yield() || !rlp_update_claim_op(RLP_FLASH_OP_SD_INSTALL)) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = rlp_update_invalidate_alt_slot();
    if (err == ESP_OK && rlp_space_supported()) {
        rlp_space_plan_t plan;
        rlp_space_current(&plan);
        if (plan.own_nvs) err = rlp_space_nvs_clear(NULL);
        esp_err_t re = rlp_space_reset();
        if (err == ESP_OK) err = re;
    }
    if (err == ESP_OK) {
        if (s_again != AGAIN_NONE) set_again(NULL);
        rlp_sec_clear_last_app_name();
        save_origin(&(rlp_inst_origin_t){ 0 }, 0U);
    }
    rlp_update_release_op(RLP_FLASH_OP_SD_INSTALL);
    return err;
}
