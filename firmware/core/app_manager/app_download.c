#include "app_manager/app_download.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "app_manager/app_download_logic.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "network_manager/http_stream.h"
#include "network_manager/network_manager.h"
#include "storage_manager/launcher_backup.h"
#include "storage_manager/storage_manager.h"
#include "update_manager/update_manager.h"
#include "web_ui/web_server.h"

#define DL_LIST_DIR   "/sdcard/overseer"
#define DL_LIST       DL_LIST_DIR "/downloads.txt"
#define DL_HOLD_US    10000000LL
#define DL_STACK      6144U
#define DL_HEAP       56000U /* Free memory before one more starts: a secure connection takes most of it */
#define DL_HEAP_BLOCK 20000U
#define DL_FILE_BUF   4096U
#define DL_SYNC       262144U /* A power cut loses at most this much */
#define DL_PATH_MAX   (RLP_FW_PATH_MAX + 8U)

typedef struct {
    uint16_t               id;
    rlp_dl_state_t         state;
    volatile bool          stop; /* The user took it off the list */
    bool                   told;
    bool                   seen;
    uint32_t               got;
    uint32_t               synced;
    FILE                  *fp;
    rlp_http_stream_res_t *res;
    char                   msg[48];
    rlp_dll_entry_t        e;
} dl_t;

_Static_assert(sizeof(((rlp_dll_entry_t *)0)->url) == RLP_INST_URL_MAX + 1U, "url");
_Static_assert(sizeof(((rlp_dll_entry_t *)0)->name) == RLP_INST_NAME_MAX + 1U, "name");
_Static_assert(sizeof(((rlp_dll_entry_t *)0)->dst) == RLP_FW_PATH_MAX, "dst");

/* A running entry is freed only by its worker, any other one by drop(). */
static SemaphoreHandle_t s_lock = NULL;
static dl_t             *s_q[RLP_DL_MAX];
static uint8_t           s_n = 0;
static uint16_t          s_next_id = 1;
static volatile int64_t  s_hold_until = 0;
static volatile bool     s_suspend = false;

static void lock(void)   { xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_lock); }

/* ---- files in /firmware ---- */
bool rlp_fw_has_room(uint32_t need) {
    uint64_t tb = 0, fb = 0;
    return esp_vfs_fat_info("/sdcard", &tb, &fb) != ESP_OK || need <= fb;
}

bool rlp_fw_rename_over(const char *tmp, const char *dst) {
    struct stat st;
    if (stat(dst, &st) == 0) {
        char sig[RLP_FW_PATH_MAX + 8U];
        if (snprintf(sig, sizeof(sig), "%s.sig", dst) < (int)sizeof(sig)) unlink(sig);
        unlink(dst);
    }
    return rename(tmp, dst) == 0;
}

void rlp_fw_write_src(const char *bin_path, const char *name, const rlp_inst_origin_t *org, const char *app_id) {
    if (!bin_path || !bin_path[0]) return;
    rlp_fml_src_t sc;
    memset(&sc, 0, sizeof(sc));
    if (name && name[0]) snprintf(sc.name, sizeof(sc.name), "%.63s", name);
    if (org && org->fid[0]) {
        snprintf(sc.fid, sizeof(sc.fid), "%.39s", org->fid);
        snprintf(sc.version, sizeof(sc.version), "%.23s", org->version);
        snprintf(sc.date, sizeof(sc.date), "%.10s", org->date);
    }
    if (app_id && app_id[0]) snprintf(sc.app, sizeof(sc.app), "%.16s", app_id);
    struct { char text[RLP_FML_SRC_FILE_MAX]; char dst[216]; char tmp[224]; } *w = malloc(sizeof(*w));
    if (!w) return;
    const size_t len = rlp_fml_src_format(&sc, w->text, sizeof(w->text));
    snprintf(w->dst, sizeof(w->dst), "%.200s.src", bin_path);
    snprintf(w->tmp, sizeof(w->tmp), "%s.part", w->dst);
    FILE *f = len > 0U ? fopen(w->tmp, "wb") : NULL;
    bool ok = f && fwrite(w->text, 1, len, f) == len;
    if (f && fclose(f) != 0) ok = false;
    if (ok) {
        unlink(w->dst);
        ok = rename(w->tmp, w->dst) == 0;
    }
    if (f && !ok) unlink(w->tmp);
    free(w);
    if (!ok) rlp_log_event(RLP_LOG_WARN, "dl", "Could not write .src sidecar");
}

bool rlp_fw_load_src(const char *bin_path, rlp_fml_src_t *out) {
    char path[216];
    if (snprintf(path, sizeof(path), "%s.src", bin_path) >= (int)sizeof(path)) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char *buf = (char *)malloc(RLP_FML_SRC_FILE_MAX + 1U); /* One more: a longer file is refused */
    const size_t got = buf ? fread(buf, 1, RLP_FML_SRC_FILE_MAX + 1U, f) : 0U;
    fclose(f);
    const bool ok = got > 0U && rlp_fml_src_parse(buf, got, out);
    free(buf);
    return ok;
}

static void part_path(const dl_t *d, char out[DL_PATH_MAX]) { snprintf(out, DL_PATH_MAX, "%s.part", d->e.dst); }

/* ---- the list, always with the lock ---- */
static bool path_in_list(const char *path) {
    for (uint8_t i = 0; i < s_n; ++i) {
        if (s_q[i]->state != RLP_DL_DONE && strcmp(s_q[i]->e.dst, path) == 0) return true;
    }
    return false;
}

static bool is_other(const char *dst) { return strncmp(dst, RLP_DLL_FILES_DIR "/", sizeof(RLP_DLL_FILES_DIR)) == 0; }

/* A file that is there is never replaced: the new one gets a number. */
static void pick_other(const char *file, char out[RLP_FW_PATH_MAX]) {
    const char *dot = strrchr(file, '.');
    struct stat st;
    snprintf(out, RLP_FW_PATH_MAX, "%s/%s", RLP_DLL_FILES_DIR, file);
    for (int n = 2; n < 100 && (path_in_list(out) || stat(out, &st) == 0); ++n) {
        const int stem = (int)(dot - file) < (int)RLP_DLL_FILE_MAX - 16 ? (int)(dot - file) : (int)RLP_DLL_FILE_MAX - 16;
        snprintf(out, RLP_FW_PATH_MAX, "%s/%.*s-%d%s", RLP_DLL_FILES_DIR, stem, file, n, dot);
    }
}

static void pick_path(const char *name, const char *fid, char out[RLP_FW_PATH_MAX]) {
    char safe[RLP_INST_NAME_MAX + 1U];
    rlp_fml_safe_fw_name(name, safe, sizeof(safe));
    snprintf(out, RLP_FW_PATH_MAX, "%s/%s", RLP_FW_DIR, safe);
    const size_t base = strlen(out) - 4U; /* Without .bin */
    for (int n = 2; n < 20; ++n) {
        struct stat st;
        rlp_fml_src_t sc;
        if (!path_in_list(out)) {
            if (stat(out, &st) != 0) return;
            if (strcmp(rlp_fw_load_src(out, &sc) ? sc.fid : "", fid) == 0) return;
        }
        snprintf(out + base, RLP_FW_PATH_MAX - base, "-%d.bin", n);
    }
}

void rlp_fw_pick_path(const char *name, const char *fid, char out[RLP_FW_PATH_MAX]) {
    lock();
    pick_path(name, fid, out);
    unlock();
}

/* The list outlives a restart. Finished entries are not needed any more. */
static void save_list(void) {
    if (!rlp_storage_sd_available()) return;
    char *line = malloc(RLP_DLL_LINE_MAX);
    FILE *f = NULL;
    bool ok = line != NULL;
    for (uint8_t i = 0; i < s_n && ok; ++i) {
        const dl_t *d = s_q[i];
        if (d->state == RLP_DL_DONE || d->stop) continue;
        if (!f) {
            mkdir(DL_LIST_DIR, 0755);
            f = fopen(DL_LIST ".part", "wb");
            ok = f && fputs(RLP_DLL_HEAD "\n", f) >= 0;
            if (!ok) break;
        }
        const size_t len = rlp_dll_format(&d->e, line, RLP_DLL_LINE_MAX);
        ok = len == 0U || fwrite(line, 1, len, f) == len;
    }
    free(line);
    if (f && fclose(f) != 0) ok = false;
    if (!ok) {
        rlp_log_event(RLP_LOG_WARN, "dl", "Could not save the download list");
        return;
    }
    unlink(DL_LIST);
    if (f) rename(DL_LIST ".part", DL_LIST);
}

static void drop(uint8_t i) {
    if (s_q[i]->state != RLP_DL_DONE) {
        char part[DL_PATH_MAX];
        part_path(s_q[i], part);
        unlink(part);
    }
    free(s_q[i]);
    for (; i + 1U < s_n; ++i) s_q[i] = s_q[i + 1U];
    s_n--;
}

static int find(uint16_t id) {
    for (uint8_t i = 0; i < s_n; ++i) if (s_q[i]->id == id) return i;
    return -1;
}

static uint8_t count(rlp_dl_state_t st) {
    uint8_t n = 0;
    for (uint8_t i = 0; i < s_n; ++i) if (s_q[i]->state == st) n++;
    return n;
}

static uint8_t pct_of(const dl_t *d) {
    if (d->state == RLP_DL_DONE) return 100U;
    if (d->e.total == 0U) return 0U;
    const uint32_t p = (uint32_t)((uint64_t)d->got * 100U / d->e.total);
    return p > 99U ? 99U : (uint8_t)p;
}

static void find_start(dl_t *d) {
    char part[DL_PATH_MAX];
    struct stat st;
    part_path(d, part);
    d->got = d->synced = stat(part, &st) == 0 && st.st_size > 0 ? rlp_dll_resume_at(&d->e, (uint32_t)st.st_size) : 0U;
}

static void set_waiting(dl_t *d) {
    d->state = RLP_DL_WAITING;
    d->e.failed = d->told = d->seen = false;
    d->msg[0] = '\0';
}

/* ---- worker ---- */
static bool dl_stop(void *user) { return ((dl_t *)user)->stop || s_suspend; }

static void dl_status(void *user, int status, uint32_t total) {
    dl_t *d = user;
    if (status != 200) return;
    lock();
    d->e.total = total;
    snprintf(d->e.etag, sizeof(d->e.etag), "%s", d->res->etag);
    save_list();
    unlock();
}

static bool dl_open(dl_t *d) {
    uint32_t need = d->e.total > d->got ? d->e.total - d->got : 0U;
    lock();
    for (uint8_t i = 0; i < s_n; ++i) {
        const dl_t *o = s_q[i];
        if (o != d && o->state == RLP_DL_RUNNING && o->e.total > o->got) need += o->e.total - o->got;
    }
    unlock();
    if (!rlp_fw_has_room(need)) {
        snprintf(d->msg, sizeof(d->msg), "Not enough space on the card");
        return false;
    }
    char part[DL_PATH_MAX];
    part_path(d, part);
    d->fp = fopen(part, d->got > 0U ? "r+b" : "wb");
    if (!d->fp) return false;
    setvbuf(d->fp, NULL, _IOFBF, DL_FILE_BUF); /* Whole blocks are much faster on the card */
    return d->got == 0U || fseek(d->fp, (long)d->got, SEEK_SET) == 0;
}

static bool dl_data(void *user, const uint8_t *data, size_t len) {
    dl_t *d = user;
    bool ok = d->fp || dl_open(d);
    ok = ok && fwrite(data, 1, len, d->fp) == len;
    if (ok) {
        d->got += (uint32_t)len;
        if (d->got - d->synced >= DL_SYNC) {
            ok = fflush(d->fp) == 0 && fsync(fileno(d->fp)) == 0;
            d->synced = d->got;
        }
    }
    if (!ok && !d->msg[0]) snprintf(d->msg, sizeof(d->msg), "Cannot write to the card");
    return ok;
}

static bool dl_close(dl_t *d) {
    const bool ok = !d->fp || fclose(d->fp) == 0;
    d->fp = NULL;
    return ok;
}

static bool dl_fetch(dl_t *d) {
    rlp_http_stream_res_t res;
    if (!rlp_http_ensure_sntp(15000)) {
        snprintf(d->msg, sizeof(d->msg), "No time from the internet");
        return false;
    }
    for (int i = 0; i < 2; ++i) {
        const rlp_http_stream_cfg_t cfg = {
            .url = d->e.url, .timeout_ms = 10000, .buf_size = 2048, .max_retries = 5, .user = d,
            .resume_from = d->got, .expected_size = d->got > 0U ? d->e.total : 0U, .etag = d->e.etag,
            .on_status = dl_status, .on_data = dl_data, .should_cancel = dl_stop, .background = true,
        };
        d->res = &res;
        const esp_err_t err = rlp_http_stream_get(&cfg, &res);
        const bool closed = dl_close(d);
        d->res = NULL;
        if (err == ESP_OK && d->got > 0U) {
            if (!closed) snprintf(d->msg, sizeof(d->msg), "Cannot write to the card");
            return closed;
        }
        if (!res.changed) break;
        lock(); /* Another file now: from the start, once */
        d->got = d->synced = d->e.total = 0U;
        d->e.etag[0] = '\0';
        unlock();
    }
    if (!d->msg[0]) snprintf(d->msg, sizeof(d->msg), "%s", res.err[0] ? res.err : "Download failed");
    return false;
}

static void dl_task(void *arg) {
    dl_t *d = arg;
    char part[DL_PATH_MAX];
    part_path(d, part);
    const bool other = is_other(d->e.dst);
    mkdir(other ? RLP_DLL_FILES_DIR : RLP_FW_DIR, 0755);
    bool ok = dl_fetch(d);
    if (ok && !d->stop) {
        ok = rlp_fw_rename_over(part, d->e.dst);
        if (ok && !other) {
            rlp_inst_origin_t from;
            memset(&from, 0, sizeof(from));
            snprintf(from.fid, sizeof(from.fid), "%s", d->e.fid);
            snprintf(from.version, sizeof(from.version), "%s", d->e.version);
            snprintf(from.date, sizeof(from.date), "%s", d->e.date);
            rlp_fw_write_src(d->e.dst, d->e.name, &from, NULL);
        } else if (!ok) snprintf(d->msg, sizeof(d->msg), "Cannot write to the card");
    }
    const bool later = !ok && !d->stop && s_suspend;
    rlp_log_event(ok || later ? RLP_LOG_INFO : RLP_LOG_WARN, "dl", "%.32s: %s", d->e.name,
                  d->stop ? "stopped" : ok ? "on the card" : later ? "goes on later" : d->msg);
    lock();
    if (d->stop) {
        drop((uint8_t)find(d->id));
    } else if (later) {
        set_waiting(d);
    } else {
        d->state = ok ? RLP_DL_DONE : RLP_DL_FAILED;
        d->e.failed = !ok;
    }
    save_list();
    unlock();
    vTaskDelete(NULL);
}

void rlp_dl_hold(void) { s_hold_until = esp_timer_get_time() + DL_HOLD_US; }

bool rlp_dl_needs_web_memory(void) {
    if (rlp_dl_running() == 0U && rlp_update_get_active_op() != RLP_FLASH_OP_NONE) return false;
    return rlp_dl_busy() && rlp_net_is_connected() && esp_timer_get_time() >= s_hold_until && !rlp_http_room_for_two();
}

static bool may_start(void) {
    /* An install or a file job first: both want the card, and an install the memory. */
    if (rlp_update_get_active_op() != RLP_FLASH_OP_NONE || !rlp_storage_sd_available()) return false;
    if (esp_timer_get_time() < s_hold_until || (rlp_web_is_running() && rlp_dl_needs_web_memory())) return false;
    if (!rlp_net_is_connected() || (rlp_dl_running() > 0U && !rlp_http_room_for_two())) return false;
    if (rlp_launcher_bkp_is_busy()) { /* It starts again when nothing else runs */
        rlp_launcher_bkp_cancel();
        return false;
    }
    return esp_get_free_heap_size() >= DL_HEAP &&
           heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) >= DL_HEAP_BLOCK;
}

static void on_restart(void);

void rlp_dl_tick(void) {
    if (!s_lock) return;
    lock();
    const bool want = count(RLP_DL_WAITING) > 0U && count(RLP_DL_RUNNING) < RLP_DL_PARALLEL;
    unlock();
    if (!want || !may_start()) return;
    static bool s_hooked = false;
    if (!s_hooked) { /* The last one to register runs first: before Wi-Fi goes off */
        s_hooked = true;
        if (esp_register_shutdown_handler(on_restart) != ESP_OK) rlp_log_event(RLP_LOG_WARN, "dl", "No restart hook");
    }
    lock();
    /* One per call: the next one sees how much memory this one takes. */
    for (uint8_t i = 0; i < s_n && !s_suspend; ++i) {
        dl_t *d = s_q[i];
        if (d->state != RLP_DL_WAITING) continue;
        find_start(d);
        d->state = RLP_DL_RUNNING;
        if (xTaskCreate(dl_task, "app_dl", DL_STACK, d, 3, NULL) != pdPASS) d->state = RLP_DL_WAITING;
        break;
    }
    unlock();
}

/* ---- interface ---- */
static void wait_stopped(int ms) {
    for (; ms > 0 && rlp_dl_running() > 0U; ms -= 20) vTaskDelay(pdMS_TO_TICKS(20));
}

void rlp_dl_suspend(void) {
    if (!s_lock) return;
    lock();
    s_suspend = true;
    unlock();
    wait_stopped(11000);
    s_suspend = false;
}

/* The half file gets its right size on the card before a restart. */
static void on_restart(void) {
    s_suspend = true;
    wait_stopped(3000);
}

static void load_list(void) {
    FILE *f = fopen(DL_LIST, "rb");
    if (!f) f = fopen(DL_LIST ".part", "rb"); /* Power cut between delete and rename */
    char *line = f ? malloc(RLP_DLL_LINE_MAX) : NULL;
    bool ok = line && fgets(line, RLP_DLL_LINE_MAX, f) && strncmp(line, RLP_DLL_HEAD "\n", sizeof(RLP_DLL_HEAD)) == 0;
    while (ok && s_n < RLP_DL_MAX && fgets(line, RLP_DLL_LINE_MAX, f)) {
        dl_t *d = calloc(1, sizeof(*d));
        if (!d) break;
        if (!rlp_dll_parse(line, &d->e) || path_in_list(d->e.dst)) {
            free(d);
            continue;
        }
        d->id = s_next_id++;
        find_start(d);
        if (d->e.failed) {
            d->state = RLP_DL_FAILED;
            d->told = d->seen = true;
            snprintf(d->msg, sizeof(d->msg), "Failed before the restart");
        }
        s_q[s_n++] = d;
    }
    free(line);
    if (f) fclose(f);
    if (s_n > 0U) rlp_log_event(RLP_LOG_INFO, "dl", "%u downloads from before the restart", (unsigned)s_n);
}

/* Deletes half files that belong to no entry. In /firmware there can be other .part files. */
static void clean_dir(const char *where, bool any) {
    DIR *dir = opendir(where);
    if (!dir) return;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        const size_t n = strlen(ent->d_name);
        if (n < (any ? 7U : 9U) || n > 90U || strcmp(ent->d_name + n - 5U, ".part") != 0) continue;
        const char *end = ent->d_name + (any ? 0U : n - 9U);
        if (!any && strcmp(end, ".bin.part") != 0 && strcmp(end, ".src.part") != 0) continue;
        char path[RLP_FW_PATH_MAX];
        int len = snprintf(path, sizeof(path), "%s/%.90s", where, ent->d_name);
        path[len - 5] = '\0';
        if (path_in_list(path) || (any && !rlp_dll_file_ok(path + strlen(where) + 1U))) continue;
        path[len - 5] = '.';
        unlink(path);
    }
    closedir(dir);
}

void rlp_dl_init(void) {
    if (s_lock) return;
    s_lock = xSemaphoreCreateMutex();
    if (!rlp_storage_sd_available()) return;
    load_list();
    clean_dir(RLP_FW_DIR, false);
    clean_dir(RLP_DLL_FILES_DIR, true);
}

static esp_err_t add(const char *url, const char *name, const rlp_inst_origin_t *from, const char *file, bool other) {
    if (!s_lock || !url || strncmp(url, "https://", 8) != 0 || strlen(url) > RLP_INST_URL_MAX) return ESP_ERR_INVALID_ARG;
    for (const char *p = url; *p; ++p) if ((unsigned char)*p <= 0x20U || *p == 0x7F) return ESP_ERR_INVALID_ARG;
    if (!rlp_storage_sd_available()) return ESP_ERR_NOT_FOUND;
    dl_t *d = calloc(1, sizeof(*d));
    if (!d) return ESP_ERR_NO_MEM;
    snprintf(d->e.url, sizeof(d->e.url), "%s", url);
    snprintf(d->e.name, sizeof(d->e.name), "%.63s", name && name[0] ? name : "app");
    rlp_dll_clean(d->e.name);
    if (from) {
        snprintf(d->e.fid, sizeof(d->e.fid), "%s", from->fid);
        snprintf(d->e.version, sizeof(d->e.version), "%s", from->version);
        snprintf(d->e.date, sizeof(d->e.date), "%s", from->date);
        rlp_dll_clean(d->e.fid);
        rlp_dll_clean(d->e.version);
        rlp_dll_clean(d->e.date);
    }

    rlp_inst_status_t ist;
    rlp_inst_get_status(&ist);
    esp_err_t err = ist.busy && strcmp(ist.name, d->e.name) == 0 ? ESP_ERR_INVALID_STATE : ESP_OK;
    lock();
    for (uint8_t i = s_n; i-- > 0U && err == ESP_OK;) {
        dl_t *o = s_q[i];
        const bool same = strcmp(o->e.url, d->e.url) == 0;
        if (same && o->state <= RLP_DL_RUNNING) err = ESP_ERR_INVALID_STATE;
        else if (same && o->state == RLP_DL_FAILED) { /* Go on with what is there */
            set_waiting(o);
            save_list();
            unlock();
            free(d);
            return ESP_OK;
        } else if (same || (o->state == RLP_DL_FAILED && strcmp(o->e.name, d->e.name) == 0 &&
                            strcmp(o->e.fid, d->e.fid) == 0)) {
            drop(i);
        }
    }
    for (uint8_t i = 0; i < s_n && s_n >= RLP_DL_MAX && err == ESP_OK;) {
        if (s_q[i]->state == RLP_DL_DONE) drop(i);
        else i++;
    }
    if (err == ESP_OK && s_n >= RLP_DL_MAX) err = ESP_ERR_NO_MEM;
    if (err == ESP_OK) {
        if (other) {
            pick_other(file, d->e.dst);
        } else if (file && file[0]) {
            snprintf(d->e.dst, sizeof(d->e.dst), "%s/%.90s", RLP_FW_DIR, file);
            if (path_in_list(d->e.dst)) err = ESP_ERR_INVALID_STATE;
        } else pick_path(d->e.name, d->e.fid, d->e.dst);
    }
    if (err == ESP_OK) {
        d->id = s_next_id++;
        s_q[s_n++] = d;
        save_list();
    }
    unlock();
    if (err != ESP_OK) free(d);
    return err;
}

esp_err_t rlp_dl_add_file(const char *url, const char *name, const rlp_inst_origin_t *from, const char *file) {
    return add(url, name, from, file, false);
}

esp_err_t rlp_dl_add_other(const char *url, const char *file) {
    if (!file || !rlp_dll_file_ok(file)) return ESP_ERR_INVALID_ARG;
    return add(url, file, NULL, file, true);
}

esp_err_t rlp_dl_add(const char *url, const char *name, const rlp_inst_origin_t *from) {
    return rlp_dl_add_file(url, name, from, NULL);
}

size_t rlp_dl_list(rlp_dl_item_t *out, size_t max) {
    if (!s_lock || !out) return 0;
    lock();
    size_t n = s_n < max ? s_n : max;
    for (size_t i = 0; i < n; ++i) {
        const dl_t *d = s_q[i];
        out[i].id = d->id;
        out[i].state = d->state;
        out[i].pct = pct_of(d);
        out[i].done_kb = d->got / 1024U;
        out[i].total_kb = d->e.total / 1024U;
        snprintf(out[i].name, sizeof(out[i].name), "%s", d->e.name);
        if (d->state == RLP_DL_WAITING && d->got > 0U && !d->stop) {
            snprintf(out[i].msg, sizeof(out[i].msg), "Waiting at %u%%", (unsigned)pct_of(d));
            continue;
        }
        snprintf(out[i].msg, sizeof(out[i].msg), "%s",
                 d->stop ? "Stopping" : d->state == RLP_DL_FAILED ? d->msg
                 : d->state == RLP_DL_DONE ? "On the card" : d->state == RLP_DL_RUNNING ? "Downloading" : "Waiting");
    }
    unlock();
    return n;
}

void rlp_dl_cancel(uint16_t id) {
    if (!s_lock) return;
    lock();
    const int i = find(id);
    if (i >= 0) {
        if (s_q[i]->state == RLP_DL_RUNNING) s_q[i]->stop = true;
        else drop((uint8_t)i);
        save_list();
    }
    unlock();
}

esp_err_t rlp_dl_retry(uint16_t id) {
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    lock();
    const int i = find(id);
    const bool ok = i >= 0 && s_q[i]->state == RLP_DL_FAILED;
    if (ok) {
        set_waiting(s_q[i]);
        save_list();
    }
    unlock();
    return ok ? ESP_OK : ESP_ERR_NOT_FOUND;
}

void rlp_dl_clear_ended(void) {
    if (!s_lock) return;
    lock();
    for (uint8_t i = s_n; i-- > 0U;) if (s_q[i]->state >= RLP_DL_DONE) drop(i);
    save_list();
    unlock();
}

void rlp_dl_cancel_all(void) {
    if (!s_lock) return;
    lock();
    for (uint8_t i = s_n; i-- > 0U;) {
        if (s_q[i]->state == RLP_DL_RUNNING) s_q[i]->stop = true;
        else drop(i);
    }
    save_list();
    unlock();
    wait_stopped(11000);
}

void rlp_dl_counts(uint8_t *active, uint8_t *failed, uint8_t *pct) {
    uint8_t a = 0, f = 0;
    uint32_t sum = 0;
    if (s_lock) {
        lock();
        for (uint8_t i = 0; i < s_n; ++i) {
            if (s_q[i]->state <= RLP_DL_RUNNING) { a++; sum += pct_of(s_q[i]); }
            else if (s_q[i]->state == RLP_DL_FAILED && !s_q[i]->seen) f++;
        }
        unlock();
    }
    if (active) *active = a;
    if (failed) *failed = f;
    if (pct) *pct = a > 0U ? (uint8_t)(sum / a) : 0U;
}

void rlp_dl_mark_seen(void) {
    if (!s_lock) return;
    lock();
    for (uint8_t i = 0; i < s_n; ++i) if (s_q[i]->state == RLP_DL_FAILED) s_q[i]->seen = true;
    unlock();
}

bool rlp_dl_busy(void) {
    uint8_t a;
    rlp_dl_counts(&a, NULL, NULL);
    return a > 0U;
}

uint8_t rlp_dl_running(void) {
    if (!s_lock) return 0;
    lock();
    const uint8_t n = count(RLP_DL_RUNNING);
    unlock();
    return n;
}

bool rlp_dl_take_event(char *msg, size_t cap) {
    if (!s_lock) return false;
    bool got = false;
    lock();
    for (uint8_t i = 0; i < s_n && !got; ++i) {
        dl_t *d = s_q[i];
        if (d->state < RLP_DL_DONE || d->told) continue;
        d->told = got = true;
        snprintf(msg, cap, "%.28s: %s", d->e.name, d->state == RLP_DL_DONE ? "On the card" : d->msg);
    }
    unlock();
    return got;
}
