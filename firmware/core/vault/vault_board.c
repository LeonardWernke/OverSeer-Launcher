#include "vault/vault_board.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "app_manager/app_space.h"
#include "bootloader_random.h"
#include "configuration_manager/configuration_manager.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "github_manager/github_manager.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/platform_util.h"
#include "network_manager/network_manager.h"
#include "network_manager/relay_logic.h"
#include "network_manager/vpn_logic.h"
#include "nvs_flash.h"
#include "storage_manager/storage_manager.h"
#include "system_manager/system_manager.h"
#include "update_manager/update_manager.h"
#include "vault/vault_extra.h"
#include "vault/vault_plain.h"
#include "vault/vault_scrub_logic.h"
#include "web_ui/web_server.h"
#include "web_ui/web_tls.h"

#define JOB_STACK 6144
#define CARD_DIR  "/sdcard/overseer/data"
#define CARD_END  "-nvs.bin"

static volatile rlp_vault_job_t s_job;
static volatile bool            s_done, s_leaving, s_ui_clean, s_moved;
static rlp_vault_result_t       s_result;

/* ---- start ---- */
void rlp_vault_seed(void) {
    uint8_t seed[RLP_VAULT_SEED_LEN];
    bootloader_random_enable();
    esp_fill_random(seed, sizeof(seed));
    bootloader_random_disable();
    rlp_vault_rng_seed(seed, sizeof(seed));
    mbedtls_platform_zeroize(seed, sizeof(seed));
}

static bool part_read(void *p, uint32_t at, void *out, size_t n) { return esp_partition_read_raw(p, at, out, n) == ESP_OK; }
static bool part_write(void *p, uint32_t at, const void *d, size_t n) { return esp_partition_write_raw(p, at, d, n) == ESP_OK; }
static bool part_erase(void *p, uint32_t at) { return esp_partition_erase_range(p, at, RLP_SCRUB_SECTOR) == ESP_OK; }

static bool scrub_part(esp_partition_subtype_t type, const char *name, bool nvs) {
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, type, name);
    uint8_t *buf = malloc(RLP_SCRUB_SECTOR);
    uint32_t n = 0;
    bool ok = p && buf;
    if (ok) {
        const rlp_scrub_io_t io = { part_read, part_write, part_erase, (void *)p };
        ok = nvs ? rlp_scrub_nvs(&io, p->size, buf, &n) : rlp_scrub_spiffs(&io, p->size, buf, &n);
        mbedtls_platform_zeroize(buf, RLP_SCRUB_SECTOR);
    }
    free(buf);
    rlp_log_event(ok ? RLP_LOG_INFO : RLP_LOG_ERR, "vault", "Old entries in %s: %lu overwritten%s", name,
                  (unsigned long)n, ok ? "" : ", then failed");
    return ok;
}

/* ---- memory ---- */
/* RAM keeps its content over a restart, and the app could read it. */
static void clean_heap(void) {
    typedef struct block { struct block *next; } block_t;
    block_t *list = NULL;
    for (;;) {
        const size_t n = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        block_t *b = n >= sizeof(block_t) ? heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) : NULL;
        if (!b) break;
        mbedtls_platform_zeroize(b, n);
        b->next = list;
        list = b;
    }
    while (list) {
        block_t *b = list;
        list = b->next;
        b->next = NULL;
        free(b);
    }
}

/* Runs in every esp_restart(), after Wi-Fi has stopped: whoever restarts the board cannot forget it. */
static void clean_ram(void) {
    if (!rlp_vault_on()) return;
    rlp_vault_forget();
    rlp_cfg_forget_secrets();
    rlp_net_forget_secrets();
    rlp_web_forget_secrets();
    rlp_web_tls_forget_secrets();
    clean_heap();
}

void rlp_vault_boot(void) {
    bool scrub = false;
    const esp_err_t err = rlp_vault_load(&scrub);
    if (err != ESP_OK) rlp_log_event(RLP_LOG_ERR, "vault", "Vault state: %s", esp_err_to_name(err));
    if (scrub) {
        /* Closed, so that no page moves meanwhile. Opening it before has cleared half-written entries. */
        nvs_flash_deinit();
        bool ok = scrub_part(ESP_PARTITION_SUBTYPE_DATA_NVS, NVS_DEFAULT_PART_NAME, true);
        const esp_err_t ne = nvs_flash_init();
        if (ne != ESP_OK) rlp_log_event(RLP_LOG_ERR, "vault", "NVS: %s", esp_err_to_name(ne));
        /* Without the vault only settings were deleted, and the files hold no passwords. */
        if (rlp_vault_on()) ok = scrub_part(ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "seerfs", false) && ok;
        if (ok && ne == ESP_OK) rlp_vault_scrub_done(); /* Otherwise once more at the next start */
    }
    /* The first one registered runs last. Always, since the vault can be turned on later. ESP-IDF has five
     * places, and they are all in use now: clock, this one, Wi-Fi, network_manager, app_download. */
    if (esp_register_shutdown_handler(clean_ram) != ESP_OK) rlp_log_event(RLP_LOG_ERR, "vault", "No restart hook");
}

/* ---- old copies behind the launcher ---- */
static bool space_read(void *p, uint32_t at, void *out, size_t n) { (void)p; return esp_flash_read(NULL, out, RLP_SPACE_OFFSET + at, n) == ESP_OK; }
static bool space_write(void *p, uint32_t at, const void *d, size_t n) { (void)p; (void)at; (void)d; (void)n; return false; }
static bool space_erase(void *p, uint32_t at) { (void)p; return esp_flash_erase_region(NULL, RLP_SPACE_OFFSET + at, RLP_SCRUB_SECTOR) == ESP_OK; }

#define MAX_NEEDLES (RLP_MAX_SAVED_NETS + 9U)
typedef struct {
    uint8_t            buf[RLP_SCRUB_SECTOR + 64U];
    uint8_t            secret[RLP_SECRET_COUNT][RLP_SECRET_MAX];
    rlp_scrub_needle_t n[MAX_NEEDLES];
    size_t             count;
} search_t;

static void add_needle(search_t *s, const void *data, size_t len, uint32_t tail) {
    if (len < 6U || s->count >= MAX_NEEDLES) return;
    s->n[s->count++] = (rlp_scrub_needle_t){ data, len > 64U ? 64U : len, tail };
}

/* Earlier layouts had the settings and files of the launcher where the app space is now. Copies in
 * unused space are erased. Inside an app or its data they stay, and *left counts them. */
static esp_err_t erase_old_copies(uint32_t *left) {
    *left = 0;
    if (!rlp_space_supported()) return ESP_OK;
    search_t *s = calloc(1, sizeof(*s));
    if (!s) return ESP_ERR_NO_MEM;
    for (int i = 0; i < RLP_SECRET_COUNT; ++i) {
        uint8_t *b = s->secret[i];
        size_t len = RLP_SECRET_MAX;
        if (rlp_plain_read((rlp_secret_t)i, b, &len) != ESP_OK) continue;
        if (i == RLP_SECRET_NETS) {
            const rlp_secret_nets_t *w = (const rlp_secret_nets_t *)b;
            for (size_t k = 0; k < RLP_MAX_SAVED_NETS; ++k) {
                const size_t pl = strnlen(w->nets[k].password, sizeof(w->nets[k].password));
                if (pl >= 8U) add_needle(s, w->nets[k].password, pl, 0);
            }
        } else if (i == RLP_SECRET_AP) {
            const rlp_secret_ap_t *a = (const rlp_secret_ap_t *)b;
            add_needle(s, a->pass, strnlen(a->pass, sizeof(a->pass)), 0);
        } else if (i == RLP_SECRET_PAT) {
            add_needle(s, b, strnlen((const char *)b, len), 0);
        } else if (i == RLP_SECRET_TLS) {
            const bool ec = len > 39U && b[5] == 0x04U && b[6] == 0x20U;
            add_needle(s, ec ? b + 7 : b, ec ? 32U : len, 0); /* The secret number itself */
        } else if (i == RLP_SECRET_MAC) {
            add_needle(s, b, len, 0);
        } else if (i == RLP_SECRET_VPN && len == sizeof(rlp_vpn_cfg_t)) {
            add_needle(s, ((const rlp_vpn_cfg_t *)b)->key, RLP_VPN_KEY_LEN, 0);
        } else if (i == RLP_SECRET_RELAY && len == sizeof(rlp_relay_cfg_t)) {
            add_needle(s, ((const rlp_relay_cfg_t *)b)->secret, sizeof(((const rlp_relay_cfg_t *)b)->secret), 0);
        } /* A PIN is too short: it would match by chance */
    }
    /* Whole settings of any version, which can hold passwords that are no longer in use */
    static const uint8_t kCfg[4][6] = { "1PLR\x01", "2PLR\x02", "3PLR\x03", "4PLR\x04" };
    for (size_t i = 0; i < 4U; ++i) add_needle(s, kCfg[i], 6U, sizeof(rlp_config_t));

    rlp_scrub_area_t used[RLP_SPACE_MAX_DATA + 2U];
    size_t uc = 0;
    rlp_space_plan_t plan;
    rlp_space_current(&plan);
    const rlp_ota_status_t *ota = rlp_update_get_status();
    if (plan.wide || ota->running_in_ota1) {
        used[uc++] = (rlp_scrub_area_t){ 0, RLP_SPACE_SIZE };
    } else {
        if (ota->alt_img_valid) used[uc++] = (rlp_scrub_area_t){ 0, ota->alt_used_bytes };
        rlp_space_data_t d;
        for (uint8_t i = 0; i <= RLP_SPACE_MAX_DATA && rlp_space_part(&plan, i, &d); ++i) {
            used[uc++] = (rlp_scrub_area_t){ d.offset, d.offset + d.size };
        }
    }
    const rlp_scrub_io_t io = { space_read, space_write, space_erase, NULL };
    uint32_t erased = 0;
    const bool ok = rlp_scrub_copies(&io, RLP_SPACE_SIZE, s->n, s->count, used, uc, s->buf, &erased, left);
    mbedtls_platform_zeroize(s, sizeof(*s));
    free(s);
    rlp_log_event(*left ? RLP_LOG_WARN : RLP_LOG_INFO, "vault", "App space: %lu old sectors erased, %lu copies in the app",
                  (unsigned long)erased, (unsigned long)*left);
    return ok ? ESP_OK : ESP_FAIL;
}

/* ---- jobs ---- */
typedef struct { rlp_vault_job_t job; char a[RLP_VAULT_PASS_MAX + 2U], b[RLP_VAULT_PASS_MAX + 2U]; } args_t;

static esp_err_t run_job(const args_t *g, uint32_t *copies) {
    if (g->job == RLP_VJOB_UNLOCK) return rlp_vault_unlock(g->a);
    if (g->job != RLP_VJOB_ON && rlp_vault_locked()) return ESP_ERR_INVALID_STATE;
    if (!rlp_update_claim_op(RLP_FLASH_OP_SWITCH)) return ESP_ERR_NOT_FINISHED;
    rlp_web_stop(); /* Nobody changes a secret meanwhile */
    esp_err_t err;
    if (g->job == RLP_VJOB_ON) {
        err = erase_old_copies(copies);
        if (err == ESP_OK) err = rlp_vault_turn_on(g->a, rlp_vault_measure_rounds());
        s_moved = err == ESP_OK; /* What is saved now would be removed at the next start */
    } else if (g->job == RLP_VJOB_CHANGE) {
        err = rlp_vault_change(g->a, g->b, rlp_vault_measure_rounds());
    } else {
        err = rlp_vault_turn_off(g->a);
        if (err == ESP_OK) rlp_cfg_save_scrubbed(); /* The networks in RAM are the newest */
    }
    rlp_update_release_op(RLP_FLASH_OP_SWITCH);
    return err;
}

static void job_task(void *arg) {
    args_t *g = arg;
    rlp_vault_result_t r = { .job = g->job };
    r.err = run_job(g, &r.copies);
    mbedtls_platform_zeroize(g, sizeof(*g));
    free(g);
    s_result = r;
    s_done = true;
    s_job = RLP_VJOB_NONE;
    vTaskDelete(NULL);
}

esp_err_t rlp_vault_job_start(rlp_vault_job_t job, const char *a, const char *b) {
    if (s_job != RLP_VJOB_NONE || s_done || s_leaving) return ESP_ERR_INVALID_STATE;
    args_t *g = calloc(1, sizeof(*g));
    if (!g) return ESP_ERR_NO_MEM;
    g->job = job;
    if (a) strlcpy(g->a, a, sizeof(g->a));
    if (b) strlcpy(g->b, b, sizeof(g->b));
    s_job = job;
    if (xTaskCreate(job_task, "vault", JOB_STACK, g, 4, NULL) == pdPASS) return ESP_OK;
    s_job = RLP_VJOB_NONE;
    mbedtls_platform_zeroize(g, sizeof(*g));
    free(g);
    return ESP_ERR_NO_MEM;
}

bool rlp_vault_job_busy(void) { return s_job != RLP_VJOB_NONE; }

bool rlp_vault_job_take(rlp_vault_result_t *out) {
    if (!s_done) return false;
    *out = s_result;
    s_done = false;
    return true;
}

bool rlp_vault_net_ok(void) {
    return !rlp_vault_locked() && !s_leaving && !s_moved && (s_job == RLP_VJOB_NONE || s_job == RLP_VJOB_UNLOCK);
}

/* ---- before an app starts ---- */
bool rlp_vault_leaving(void) { return s_leaving; }
void rlp_vault_ui_clean(void) { s_ui_clean = true; }

static void leave_task(void *arg) {
    (void)arg;
    rlp_web_stop();
    rlp_net_shutdown();
    /* Without a connection a running request ends soon. It may hold the GitHub token. */
    for (int i = 0; i < 40; ++i) {
        rlp_gh_status_t gs;
        rlp_gh_get_status(&gs);
        if (!gs.busy && s_ui_clean) break;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    vTaskDelay(pdMS_TO_TICKS(100)); /* The idle task frees the stacks of ended tasks */
    esp_restart(); /* clean_ram() */
}

void rlp_vault_restart(void) {
    if (!rlp_vault_on()) esp_restart();
    s_leaving = true;
    /* The web server cannot be stopped from its own task, so another one does it. */
    if (xTaskCreate(leave_task, "vault_bye", 6144, NULL, 5, NULL) != pdPASS) esp_restart();
}

/* ---- older launchers ---- */
static bool s_allow_old;
void rlp_vault_allow_old(bool yes) { s_allow_old = yes; }
bool rlp_vault_old_allowed(void) { return s_allow_old || !rlp_vault_on(); }

esp_err_t rlp_vault_check_launcher(const void *partition, uint32_t size) {
    if (rlp_vault_old_allowed()) return ESP_OK;
    const esp_partition_t *p = partition;
    uint8_t *buf = malloc(RLP_SCRUB_SECTOR);
    if (!buf) return ESP_ERR_NO_MEM;
    if (size == 0U || size > p->size) size = p->size;
    size_t at = 0;
    esp_err_t err = ESP_ERR_INVALID_VERSION;
    for (uint32_t off = 0; off < size; off += RLP_SCRUB_SECTOR) {
        const size_t n = size - off < RLP_SCRUB_SECTOR ? size - off : RLP_SCRUB_SECTOR;
        const esp_err_t re = esp_partition_read(p, off, buf, n);
        if (re != ESP_OK || rlp_vault_mark_feed(&at, buf, n)) {
            err = re;
            break;
        }
    }
    free(buf);
    if (err != ESP_OK) rlp_log_event(RLP_LOG_WARN, "vault", "This launcher does not know the vault: %s", esp_err_to_name(err));
    return err;
}

/* ---- SD card ---- */
static uint32_t card_walk(bool remove_them) {
    if (!rlp_storage_sd_available()) return 0;
    uint32_t seen = 0, skip = 0;
    char path[320];
    for (;;) { /* The folder is read anew after each delete */
        DIR *d = opendir(CARD_DIR);
        if (!d) return seen;
        struct dirent *e;
        uint32_t at = 0;
        bool hit = false;
        while (!hit && (e = readdir(d)) != NULL) {
            const size_t l = strlen(e->d_name), el = sizeof(CARD_END) - 1U;
            if (l <= el || strcasecmp(e->d_name + l - el, CARD_END) != 0) continue;
            if (!remove_them) seen++;
            else if (at++ >= skip) {
                snprintf(path, sizeof(path), CARD_DIR "/%.255s", e->d_name);
                hit = true;
            }
        }
        closedir(d);
        if (!hit) return remove_them ? skip : seen;
        if (!rlp_sys_shred_file(path)) skip++;
    }
}

uint32_t rlp_vault_card_backups(void) { return card_walk(false); }
uint32_t rlp_vault_card_delete(void) {
    const uint32_t left = card_walk(true);
    rlp_log_event(left ? RLP_LOG_WARN : RLP_LOG_INFO, "vault", "App settings on the SD card deleted, %lu left", (unsigned long)left);
    return left;
}
