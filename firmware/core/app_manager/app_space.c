#include "app_manager/app_space.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_manager/app_wide.h"
#include "esp_bootloader_desc.h"
#include "esp_flash.h"
#include "esp_flash_internal.h"
#include "esp_flash_partitions.h"
#include "esp_ota_ops.h"
#include "esp_rom_md5.h"
#include "esp_system.h"
#include "logging_manager/logging_manager.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "storage_manager/storage_manager.h"

#define SPACE_NVS_NS   "rlp_space"
#define SPACE_NVS_KEY  "plan"
#define SPACE_NVS_OWNER "own" /* App whose settings are in the app's settings partition */
#define SPACE_ENC_MAX  80U
/* From this version on, the bootloader repairs a table whose write was interrupted. */
#define SPACE_BOOTLOADER_MIN 3U

static const esp_partition_t *s_region;
static bool             s_can_write;
static rlp_space_plan_t s_plan;

static void md5(const uint8_t *data, size_t len, uint8_t out[16]) {
    md5_context_t c;
    esp_rom_md5_init(&c);
    esp_rom_md5_update(&c, data, len);
    esp_rom_md5_final(out, &c);
}

static void default_plan(rlp_space_plan_t *p) {
    memset(p, 0, sizeof(*p));
    p->app_size = RLP_SPACE_SIZE;
}

static bool load_plan(rlp_space_plan_t *out) {
    uint8_t enc[SPACE_ENC_MAX];
    size_t len = sizeof(enc);
    nvs_handle_t h = 0;
    if (nvs_open(SPACE_NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    esp_err_t err = nvs_get_blob(h, SPACE_NVS_KEY, enc, &len);
    nvs_close(h);
    return err == ESP_OK && rlp_space_decode(enc, len, out);
}

static esp_err_t save_plan(const rlp_space_plan_t *plan) {
    uint8_t enc[SPACE_ENC_MAX];
    size_t len = rlp_space_encode(plan, enc, sizeof(enc));
    if (len == 0U) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(SPACE_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, SPACE_NVS_KEY, enc, len);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

/* Apps share the settings partition and may erase it. The table still describes their data then. */
static bool plan_from_table(bool wide, rlp_space_plan_t *out) {
    rlp_space_plan_t p;
    default_plan(&p);
    p.wide = wide;
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, NULL);
    for (; it != NULL; it = esp_partition_next(it)) {
        const esp_partition_t *e = esp_partition_get(it);
        if (e->address < RLP_SPACE_OFFSET || strcmp(e->label, "seerfs") == 0) continue;
        if (e->subtype == ESP_PARTITION_SUBTYPE_DATA_NVS) {
            p.own_nvs = e->address == RLP_SPACE_OFFSET + rlp_space_nvs_at(&p);
            continue;
        }
        if (p.count == RLP_SPACE_MAX_DATA) { p.count = 0; break; }
        rlp_space_data_t *d = &p.data[p.count++];
        memcpy(d->label, e->label, sizeof(d->label));
        d->subtype = (uint8_t)e->subtype;
        d->size = e->size;
        d->offset = e->address - RLP_SPACE_OFFSET;
        d->has_content = true;
    }
    esp_partition_iterator_release(it);
    if (p.count == 0 && !p.own_nvs) return false;
    p.app_size = (p.count ? p.data[0].offset : rlp_space_nvs_at(&p)) + (wide ? RLP_WIDE_HEAD : 0U);
    uint8_t enc[SPACE_ENC_MAX];
    return rlp_space_decode(enc, rlp_space_encode(&p, enc, sizeof(enc)), out);
}

/* In the table, the app's settings partition has the name every app looks for: "nvs". The launcher
 * needs that name for its own one. The partition list in RAM is ours alone, so swap it there. */
void rlp_space_claim_nvs(void) {
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, NULL);
    for (; it != NULL; it = esp_partition_next(it)) {
        esp_partition_t *e = (esp_partition_t *)esp_partition_get(it);
        const char *label = e->address == 0x9000U ? NVS_DEFAULT_PART_NAME : RLP_SPACE_APP_NVS;
        snprintf(e->label, sizeof(e->label), "%s", label);
    }
    esp_partition_iterator_release(it);
}

bool rlp_space_nvs_is_of(const char *name) {
    char own[64] = "";
    size_t len = sizeof(own);
    nvs_handle_t h = 0;
    if (nvs_open(SPACE_NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    esp_err_t err = nvs_get_str(h, SPACE_NVS_OWNER, own, &len);
    nvs_close(h);
    return err == ESP_OK && name && name[0] && strcmp(own, name) == 0;
}

static esp_err_t set_nvs_owner(const char *name) {
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(SPACE_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = name ? nvs_set_str(h, SPACE_NVS_OWNER, name) : nvs_erase_key(h, SPACE_NVS_OWNER);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

esp_err_t rlp_space_nvs_forget(void) { return set_nvs_owner(NULL); }

esp_err_t rlp_space_nvs_clear(const char *name) {
    if (!s_region) return ESP_ERR_NOT_SUPPORTED;
    esp_err_t err = set_nvs_owner(NULL);
    if (err == ESP_OK) err = esp_partition_erase_range(s_region, rlp_space_nvs_at(&s_plan), RLP_SPACE_NVS_SIZE);
    if (err == ESP_OK && name && name[0]) err = set_nvs_owner(name);
    return err;
}

/* The web page looks into the app's settings. They are open only while it does. */
bool rlp_space_nvs_open(void) {
    if (!s_region || !s_plan.own_nvs) return false;
    static esp_partition_t part;
    part = *s_region;
    part.address = RLP_SPACE_OFFSET + rlp_space_nvs_at(&s_plan);
    part.size = RLP_SPACE_NVS_SIZE;
    part.type = ESP_PARTITION_TYPE_DATA;
    part.subtype = ESP_PARTITION_SUBTYPE_DATA_NVS;
    part.readonly = false;
    snprintf(part.label, sizeof(part.label), "%s", RLP_SPACE_APP_NVS);
    return nvs_flash_init_partition_ptr(&part) == ESP_OK;
}

void rlp_space_nvs_close(void) { nvs_flash_deinit_partition(RLP_SPACE_APP_NVS); }

/* Writes only when flash differs. The protection is lifted for this one sector write. */
static esp_err_t write_table(const rlp_space_plan_t *plan) {
    uint8_t *want = malloc(RLP_SPACE_TABLE_LEN * 2U);
    if (!want) return ESP_ERR_NO_MEM;
    uint8_t *have = want + RLP_SPACE_TABLE_LEN;
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (rlp_space_build_table(plan, md5, want)) {
        err = esp_flash_read(esp_flash_default_chip, have, ESP_PARTITION_TABLE_OFFSET, RLP_SPACE_TABLE_LEN);
        if (err == ESP_OK && memcmp(want, have, RLP_SPACE_TABLE_LEN) != 0) {
            esp_flash_set_dangerous_write_protection(esp_flash_default_chip, false);
            for (int attempt = 0; attempt < 3; ++attempt) {
                err = esp_flash_erase_region(esp_flash_default_chip, ESP_PARTITION_TABLE_OFFSET, 0x1000U);
                if (err == ESP_OK) err = esp_flash_write(esp_flash_default_chip, want, ESP_PARTITION_TABLE_OFFSET, RLP_SPACE_TABLE_LEN);
                if (err == ESP_OK) err = esp_flash_read(esp_flash_default_chip, have, ESP_PARTITION_TABLE_OFFSET, RLP_SPACE_TABLE_LEN);
                if (err == ESP_OK && memcmp(want, have, RLP_SPACE_TABLE_LEN) != 0) err = ESP_ERR_INVALID_CRC;
                if (err == ESP_OK) break;
            }
            esp_flash_set_dangerous_write_protection(esp_flash_default_chip, true);
            rlp_log_event(err == ESP_OK ? RLP_LOG_INFO : RLP_LOG_ERR, "space", "App space: app %lu KB, %u data parts: %s",
                          (unsigned long)(plan->app_size / 1024U), (unsigned)plan->count, esp_err_to_name(err));
        }
    }
    free(want);
    return err;
}

esp_err_t rlp_space_init(void) {
    default_plan(&s_plan);
    s_region = NULL;
    const esp_partition_t *home = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    const esp_partition_t *app = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, NULL);
    const esp_partition_t *sto = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "seerfs");
    if (!home || !app || !sto) return ESP_ERR_NOT_SUPPORTED;
    const bool wide = home->address == LDR_SLOT_OFFSET && app->address == RLP_WIDE_LOADER &&
                      sto->address == RLP_WIDE_SEERFS;
    if (!wide && (home->size != 0x150000U || app->address != RLP_SPACE_OFFSET || sto->address != RLP_HOME_SEERFS)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    /* The partition list is a RAM copy made for this start. Widening ota_1 there lets the normal
     * bounds-checked partition calls reach the whole app space, whatever the table says now. */
    ((esp_partition_t *)home)->size = 0x150000U;
    ((esp_partition_t *)app)->address = RLP_SPACE_OFFSET;
    ((esp_partition_t *)app)->size = RLP_SPACE_SIZE;
    s_region = app;

    esp_bootloader_desc_t bld = {0};
    s_can_write = esp_ota_get_bootloader_description(NULL, &bld) == ESP_OK && bld.version >= SPACE_BOOTLOADER_MIN;

    rlp_space_plan_t stored;
    if (!s_can_write) return ESP_OK;
    esp_err_t err = ESP_OK;
    if (!load_plan(&stored)) {
        if (plan_from_table(wide, &stored)) err = save_plan(&stored);
        else default_plan(&stored);
    }
    if (err == ESP_OK) err = write_table(&stored);
    if (err == ESP_OK && stored.wide != wide) {
        /* A change was interrupted. The launcher's files are in another place now: start again. */
        rlp_log_event(RLP_LOG_WARN, "space", "App space repaired, restarting");
        esp_restart();
    }
    if (err == ESP_OK) s_plan = stored;
    return err;
}

bool rlp_space_supported(void) { return s_region != NULL; }

bool rlp_space_can_write(void) { return s_region != NULL && s_can_write; }

const esp_partition_t *rlp_space_region(void) { return s_region; }

void rlp_space_current(rlp_space_plan_t *out) {
    if (out) *out = s_plan;
}

esp_err_t rlp_space_apply(const rlp_space_plan_t *plan) {
    if (!s_region || !plan) return ESP_ERR_NOT_SUPPORTED;
    if (!s_can_write) return plan->count == 0U && !plan->own_nvs ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
    if (plan->wide != s_plan.wide) {
        esp_err_t me = rlp_storage_move_files(plan->wide ? RLP_WIDE_SEERFS : RLP_HOME_SEERFS);
        if (me != ESP_OK) return me;
        if (s_plan.wide) rlp_wide_forget();
    }
    /* Stored first: after a power loss the next start finishes the job from NVS. */
    esp_err_t err = save_plan(plan);
    if (err != ESP_OK && plan->wide != s_plan.wide) {
        rlp_storage_move_files(s_plan.wide ? RLP_WIDE_SEERFS : RLP_HOME_SEERFS);
    }
    if (err == ESP_OK) err = write_table(plan);
    if (err == ESP_OK) s_plan = *plan;
    return err;
}

esp_err_t rlp_space_reset(void) {
    if (!s_region) return ESP_OK;
    rlp_space_plan_t p;
    default_plan(&p);
    return rlp_space_apply(&p);
}
