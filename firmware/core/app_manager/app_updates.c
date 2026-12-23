#include "app_manager/app_updates.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "app_manager/app_catalog.h"
#include "app_manager/app_catalog_logic.h"
#include "app_manager/app_download.h"
#include "app_manager/app_download_logic.h"
#include "app_manager/app_install.h"
#include "app_manager/app_wide.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "network_manager/http_stream.h"
#include "network_manager/network_manager.h"
#include "storage_manager/sd_firmware_logic.h"
#include "storage_manager/storage_manager.h"

#define UPD_DIR       "/sdcard/overseer"
#define UPD_FILE      UPD_DIR "/updates.txt"
#define UPD_HEAD      "overseer-updates 1"
#define UPD_LINE_MAX  400U
#define UPD_STACK     6144U
#define UPD_MAX_AGE   86400
#define UPD_WAIT_US   20000000LL /* After the network is up */
#define UPD_AGAIN_US  86400000000LL /* A board that is never switched off */
#define UPD_FAILED_US 3600000000LL  /* The server did not answer */
#define UPD_BROKEN_US 60000000LL    /* Something else needed the network */
#define UPD_HEAP      60000U
#define UPD_MAX_APPS  (RLP_SD_FW_MAX_FILES + 1U)

/* The newest version of an app that fits this board. No date: there is none. */
typedef struct known {
    struct known *next;
    char fid[40];
    char version[24];
    char date[11];
    char url[];
} known_t;

typedef struct {
    char    file[RLP_SD_FW_NAME_MAX + 1U]; /* "" = the installed app */
    char    name[64];
    char    fid[40];
    char    have[11];
    char    version[24];
    char    date[11];
    char   *url;
} app_t;

static SemaphoreHandle_t s_lock = NULL;
static app_t            *s_upd = NULL; /* Only apps with an update */
static uint8_t           s_upd_n = 0;
static volatile bool     s_busy = false;
static volatile bool     s_event = false;
static volatile bool     s_due = true;
static volatile bool     s_fresh = false; /* Do not trust the saved answers */
static int64_t           s_up_since = 0;
static volatile int64_t  s_next = 0; /* Next check without a reason, 0: none yet */

static void free_apps(app_t *a, uint8_t n) {
    for (uint8_t i = 0; a && i < n; ++i) free(a[i].url);
    free(a);
}

/* ---- saved answers ---- */
static known_t *known_new(const char *fid, const char *version, const char *date, const char *url) {
    known_t *k = calloc(1, sizeof(*k) + strlen(url) + 1U);
    if (!k) return NULL;
    snprintf(k->fid, sizeof(k->fid), "%s", fid);
    snprintf(k->version, sizeof(k->version), "%s", version);
    snprintf(k->date, sizeof(k->date), "%s", date);
    strcpy(k->url, url);
    rlp_dll_clean(k->fid);
    rlp_dll_clean(k->version);
    rlp_dll_clean(k->date);
    return k;
}

static const known_t *known_find(const known_t *k, const char *fid) {
    while (k && strcmp(k->fid, fid) != 0) k = k->next;
    return k;
}

static known_t *known_load(long long *checked) {
    known_t *list = NULL;
    *checked = 0;
    FILE *f = fopen(UPD_FILE, "rb");
    char *line = f ? malloc(UPD_LINE_MAX) : NULL;
    if (line && fgets(line, UPD_LINE_MAX, f) && strncmp(line, UPD_HEAD " ", sizeof(UPD_HEAD)) == 0) {
        *checked = strtoll(line + sizeof(UPD_HEAD), NULL, 10);
        for (uint8_t n = 0; n < UPD_MAX_APPS && fgets(line, UPD_LINE_MAX, f);) {
            char *v[4];
            if (rlp_dll_split(line, v, 4) != 4U || !v[0][0]) continue;
            if (v[2][0] && strncmp(v[3], "https://", 8) != 0) continue;
            known_t *k = known_new(v[0], v[1], v[2], v[3]);
            if (!k) break;
            k->next = list;
            list = k;
            n++;
        }
    }
    free(line);
    if (f) fclose(f);
    return list;
}

static void known_save(const known_t *list, long long checked) {
    if (!rlp_storage_sd_available()) return;
    mkdir(UPD_DIR, 0755);
    FILE *f = fopen(UPD_FILE ".part", "wb");
    if (!f) return;
    char num[24]; /* The small printf has no 64 bit numbers */
    snprintf(num, sizeof(num), "%lu", (unsigned long)checked);
    bool ok = fprintf(f, UPD_HEAD " %s\n", num) > 0;
    for (; list && ok; list = list->next) {
        ok = fprintf(f, "%s\t%s\t%s\t%s\n", list->fid, list->version, list->date, list->url) > 0;
    }
    ok = fclose(f) == 0 && ok;
    unlink(ok ? UPD_FILE : UPD_FILE ".part");
    if (ok) rename(UPD_FILE ".part", UPD_FILE);
}

/* ---- check ---- */
static uint8_t gather(app_t *a) {
    uint8_t n = 0;
    rlp_inst_origin_t org;
    if (rlp_inst_app_origin(&org) && org.fid[0]) {
        snprintf(a[0].fid, sizeof(a[0].fid), "%s", org.fid);
        snprintf(a[0].have, sizeof(a[0].have), "%s", org.date);
        rlp_inst_app_name(a[0].name, sizeof(a[0].name));
        n = 1;
    }
    DIR *d = rlp_storage_sd_available() ? opendir(RLP_FW_DIR) : NULL;
    struct dirent *ent;
    while (d && n < UPD_MAX_APPS && (ent = readdir(d)) != NULL) {
        if (rlp_sd_fw_check_name(ent->d_name) != RLP_SD_NAME_OK) continue;
        char path[RLP_FW_PATH_MAX];
        rlp_fml_src_t sc;
        snprintf(path, sizeof(path), RLP_FW_DIR "/%.90s", ent->d_name);
        if (!rlp_fw_load_src(path, &sc) || !sc.fid[0]) continue;
        snprintf(a[n].file, sizeof(a[n].file), "%.63s", ent->d_name);
        snprintf(a[n].name, sizeof(a[n].name), "%.63s", sc.name[0] ? sc.name : ent->d_name);
        snprintf(a[n].fid, sizeof(a[n].fid), "%s", sc.fid);
        snprintf(a[n].have, sizeof(a[n].have), "%s", sc.date);
        n++;
    }
    if (d) closedir(d);
    return n;
}

/* Something else wants the network, the card or the memory: go on later with what is still missing. */
static bool must_stop(void *user) {
    (void)user;
    return rlp_dl_busy() || rlp_inst_is_busy() || !rlp_net_is_connected();
}

static known_t *ask(const char *fid) {
    rlp_cat_l_version_t *v = calloc(RLP_CAT_MAX_VERSIONS, sizeof(*v));
    size_t n = 0, best = SIZE_MAX;
    if (!v) return NULL;
    known_t *k = NULL;
    if (rlp_cat_fetch_versions(fid, v, RLP_CAT_MAX_VERSIONS, &n, must_stop) == ESP_OK) {
        for (size_t i = 0; i < n; ++i) {
            const uint32_t size = v[i].app_size ? v[i].app_size : v[i].file_size;
            if (size > rlp_wide_max_bytes()) continue;
            if (best == SIZE_MAX || strcmp(v[i].date, v[best].date) > 0) best = i;
        }
        k = best == SIZE_MAX ? known_new(fid, "", "", "") : known_new(fid, v[best].version, v[best].date, v[best].url);
    }
    free(v);
    return k;
}

static void upd_task(void *arg) {
    (void)arg;
    app_t *a = calloc(UPD_MAX_APPS, sizeof(*a));
    uint8_t n = a ? gather(a) : 0U, asked = 0, missing = 0, failed = 0;
    long long checked = 0;
    const long long now = (long long)time(NULL);
    known_t *known = known_load(&checked);
    const bool old = s_fresh || now < checked || now - checked > UPD_MAX_AGE;
    known_t *use = old ? NULL : known;

    for (uint8_t i = 0; i < n; ++i) {
        if (known_find(use, a[i].fid)) continue;
        known_t *k = must_stop(NULL) ? NULL : ask(a[i].fid);
        if (!k && must_stop(NULL)) {
            missing++;
            continue;
        }
        if (!k) { /* Perhaps the app is gone. An old answer is better than none. */
            const known_t *was = known_find(known, a[i].fid);
            k = was ? known_new(was->fid, was->version, was->date, was->url) : known_new(a[i].fid, "", "", "");
            failed++;
            if (!k) continue;
        }
        k->next = use;
        use = k;
        asked++;
    }
    /* An unfinished round keeps its old time: the next one asks again. */
    const bool dead = asked > 0U && failed >= asked; /* No answer at all: the server, not the apps */
    if (asked > 0U && !dead && (!old || missing == 0U)) known_save(use, old ? now : checked);

    uint8_t m = 0;
    for (uint8_t i = 0; i < n; ++i) {
        const known_t *k = known_find(use, a[i].fid);
        if (!k && old) k = known_find(known, a[i].fid);
        if (!k || !k->date[0] || !rlp_cat_is_newer(a[i].have, k->date)) continue;
        app_t t = a[i];
        snprintf(t.version, sizeof(t.version), "%s", k->version);
        snprintf(t.date, sizeof(t.date), "%s", k->date);
        t.url = strdup(k->url);
        if (t.url) a[m++] = t;
    }
    if (asked > 0U || missing > 0U) {
        rlp_log_event(RLP_LOG_INFO, "upd", "App updates: %u of %u apps, %u asked, %u without answer",
                      (unsigned)m, (unsigned)n, (unsigned)asked, (unsigned)(missing + failed));
    }
    if (use != known) { /* `use` ends in the old list only when that one is still good */
        while (use && use != known) { known_t *nx = use->next; free(use); use = nx; }
    }
    while (known) { known_t *nx = known->next; free(known); known = nx; }
    if (a) {
        app_t *fit = m > 0U ? realloc(a, m * sizeof(*a)) : NULL;
        if (m == 0U) free(a);
        a = m == 0U ? NULL : fit ? fit : a;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    app_t *gone = s_upd;
    const uint8_t gone_n = s_upd_n;
    s_upd = a;
    s_upd_n = m;
    xSemaphoreGive(s_lock);
    free_apps(gone, gone_n);
    if (missing == 0U && !dead) s_fresh = false;
    s_next = esp_timer_get_time() + (missing > 0U ? UPD_BROKEN_US : dead ? UPD_FAILED_US : UPD_AGAIN_US);
    s_event = true;
    s_busy = false;
    vTaskDelete(NULL);
}

void rlp_upd_tick(bool idle) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!rlp_net_is_connected()) {
        s_up_since = 0;
        return;
    }
    const int64_t now = esp_timer_get_time();
    if (s_up_since == 0) s_up_since = now;
    const bool due = s_due || (s_next != 0 && now >= s_next);
    if (!idle || !due || s_busy || now - s_up_since < UPD_WAIT_US || must_stop(NULL) ||
        time(NULL) < 1700000000 || esp_get_free_heap_size() < UPD_HEAP) return;
    s_due = false;
    s_busy = true;
    if (xTaskCreate(upd_task, "app_upd", UPD_STACK, NULL, 2, NULL) != pdPASS) s_busy = false;
}

esp_err_t rlp_upd_check_now(void) {
    if (!rlp_net_is_connected()) return ESP_ERR_INVALID_STATE;
    s_fresh = true;
    s_due = true;
    s_up_since = 1;
    return ESP_OK;
}

void rlp_upd_files_changed(void) { s_due = true; }
bool rlp_upd_busy(void) { return s_busy; }

bool rlp_upd_take_event(void) {
    const bool e = s_event;
    s_event = false;
    return e;
}

/* ---- answers ---- */
static void lock(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }

uint8_t rlp_upd_count(void) {
    uint8_t n = 0;
    lock();
    for (uint8_t i = 0; i < s_upd_n; ++i) if (s_upd[i].file[0]) n++;
    unlock();
    return n;
}

bool rlp_upd_names(char *out, size_t cap) {
    size_t at = 0;
    out[0] = '\0';
    lock();
    for (uint8_t i = 0; i < s_upd_n && at + 1U < cap; ++i) {
        if (!s_upd[i].file[0]) continue;
        const int n = snprintf(out + at, cap - at, "%s%s", at ? ", " : "", s_upd[i].name);
        if (n > 0) at += (size_t)n;
    }
    unlock();
    return out[0] != '\0';
}

bool rlp_upd_of_file(const char *file, char version[24]) {
    bool found = false;
    lock();
    for (uint8_t i = 0; i < s_upd_n && !found; ++i) {
        if (!s_upd[i].file[0] || strcmp(s_upd[i].file, file) != 0) continue;
        found = true;
        if (version) snprintf(version, 24, "%s", s_upd[i].version);
    }
    unlock();
    return found;
}

bool rlp_upd_of_installed(const char *fid, char version[24], char date[11]) {
    bool found = false;
    lock();
    if (s_upd_n > 0U && !s_upd[0].file[0] && strcmp(s_upd[0].fid, fid) == 0) {
        found = true;
        snprintf(version, 24, "%s", s_upd[0].version);
        snprintf(date, 11, "%s", s_upd[0].date);
    }
    unlock();
    return found;
}

uint8_t rlp_upd_download(const char *file) {
    uint8_t done = 0;
    lock();
    for (uint8_t i = 0; i < s_upd_n;) {
        app_t *u = &s_upd[i];
        if (!u->file[0] || (file && strcmp(u->file, file) != 0)) {
            i++;
            continue;
        }
        rlp_inst_origin_t from;
        memset(&from, 0, sizeof(from));
        snprintf(from.fid, sizeof(from.fid), "%s", u->fid);
        snprintf(from.version, sizeof(from.version), "%s", u->version);
        snprintf(from.date, sizeof(from.date), "%s", u->date);
        const esp_err_t err = rlp_dl_add_file(u->url, u->name, &from, u->file);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) break; /* List full, no card */
        done++;
        free(u->url);
        for (uint8_t k = i; k + 1U < s_upd_n; ++k) s_upd[k] = s_upd[k + 1U];
        s_upd_n--;
    }
    unlock();
    return done;
}
