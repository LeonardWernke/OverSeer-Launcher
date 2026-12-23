#include "app_manager/app_download.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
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
#include "storage_manager/storage_manager.h"
#include "web_ui/web_server.h"

#define DL_HOLD_US    10000000LL
#define DL_STACK      6144U
#define DL_HEAP       56000U /* Free memory before one more starts: a secure connection takes most of it */
#define DL_HEAP_BLOCK 20000U

typedef struct {
    uint16_t          id;
    rlp_dl_state_t    state;
    volatile bool     stop; /* The user took it off the list */
    bool              told;
    bool              seen;
    uint32_t          got;
    uint32_t          total;
    FILE             *fp;
    rlp_inst_origin_t from;
    char              name[RLP_INST_NAME_MAX + 1U];
    char              msg[48];
    char              dst[RLP_FW_PATH_MAX];
    char              tmp[RLP_FW_PATH_MAX + 8U];
    char              url[RLP_INST_URL_MAX + 1U];
} dl_t;

/* A running entry is freed only by its worker, any other one by drop(). */
static SemaphoreHandle_t s_lock = NULL;
static dl_t             *s_q[RLP_DL_MAX];
static uint8_t           s_n = 0;
static uint16_t          s_next_id = 1;
static volatile int64_t  s_hold_until = 0;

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

/* With the lock. */
static bool path_in_queue(const char *path) {
    for (uint8_t i = 0; i < s_n; ++i) {
        if (s_q[i]->state <= RLP_DL_RUNNING && strcmp(s_q[i]->dst, path) == 0) return true;
    }
    return false;
}

static void pick_path(const char *name, const char *fid, char out[RLP_FW_PATH_MAX]) {
    char safe[RLP_INST_NAME_MAX + 1U];
    rlp_fml_safe_fw_name(name, safe, sizeof(safe));
    snprintf(out, RLP_FW_PATH_MAX, "%s/%s", RLP_FW_DIR, safe);
    const size_t base = strlen(out) - 4U; /* Without .bin */
    for (int n = 2; n < 20; ++n) {
        struct stat st;
        rlp_fml_src_t sc;
        if (!path_in_queue(out)) {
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

/* ---- the list, always with the lock ---- */
static void drop(uint8_t i) {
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
    if (d->total == 0U) return 0U;
    const uint32_t p = (uint32_t)((uint64_t)d->got * 100U / d->total);
    return p > 99U ? 99U : (uint8_t)p;
}

/* ---- worker ---- */
static bool dl_stop(void *user) { return ((dl_t *)user)->stop; }

static void dl_status(void *user, int status, uint32_t total) {
    dl_t *d = user;
    if (status == 200) d->total = total;
}

static bool dl_data(void *user, const uint8_t *data, size_t len) {
    dl_t *d = user;
    if (!d->fp) {
        uint32_t need = d->total;
        lock();
        for (uint8_t i = 0; i < s_n; ++i) {
            const dl_t *o = s_q[i];
            if (o != d && o->state == RLP_DL_RUNNING && o->total > o->got) need += o->total - o->got;
        }
        unlock();
        if (!rlp_fw_has_room(need)) {
            snprintf(d->msg, sizeof(d->msg), "Not enough space on the card");
            return false;
        }
        d->fp = fopen(d->tmp, "wb");
    }
    if (!d->fp || fwrite(data, 1, len, d->fp) != len) {
        snprintf(d->msg, sizeof(d->msg), "Cannot write to the card");
        return false;
    }
    d->got += (uint32_t)len;
    return true;
}

static void dl_task(void *arg) {
    dl_t *d = arg;
    bool ok = false;
    rlp_http_stream_res_t res;
    memset(&res, 0, sizeof(res));
    mkdir(RLP_FW_DIR, 0755);
    if (!rlp_http_ensure_sntp(15000)) {
        snprintf(d->msg, sizeof(d->msg), "No time from the internet");
    } else {
        const rlp_http_stream_cfg_t cfg = {
            .url = d->url, .timeout_ms = 10000, .buf_size = 2048, .max_retries = 5, .user = d,
            .on_status = dl_status, .on_data = dl_data, .should_cancel = dl_stop, .background = true,
        };
        ok = rlp_http_stream_get(&cfg, &res) == ESP_OK && d->got > 0U;
        if (!ok && !d->msg[0]) snprintf(d->msg, sizeof(d->msg), "%s", res.err[0] ? res.err : "Download failed");
    }
    if (d->fp && fclose(d->fp) != 0 && ok) {
        ok = false;
        snprintf(d->msg, sizeof(d->msg), "Cannot write to the card");
    }
    d->fp = NULL;
    if (ok && !d->stop) {
        ok = rlp_fw_rename_over(d->tmp, d->dst);
        if (ok) rlp_fw_write_src(d->dst, d->name, &d->from, NULL);
        else snprintf(d->msg, sizeof(d->msg), "Cannot write to the card");
    }
    if (!ok || d->stop) unlink(d->tmp);

    rlp_log_event(ok ? RLP_LOG_INFO : RLP_LOG_WARN, "dl", "%.32s: %s", d->name,
                  d->stop ? "stopped" : ok ? "on the card" : d->msg);
    lock();
    if (d->stop) {
        drop((uint8_t)find(d->id));
    } else {
        d->state = ok ? RLP_DL_DONE : RLP_DL_FAILED;
    }
    unlock();
    vTaskDelete(NULL);
}

void rlp_dl_hold(void) { s_hold_until = esp_timer_get_time() + DL_HOLD_US; }

bool rlp_dl_needs_web_memory(void) {
    return rlp_dl_busy() && rlp_net_is_connected() && esp_timer_get_time() >= s_hold_until && !rlp_http_room_for_two();
}

static bool may_start(void) {
    if (esp_timer_get_time() < s_hold_until || (rlp_web_is_running() && rlp_dl_needs_web_memory())) return false;
    return rlp_net_is_connected() && (rlp_dl_running() == 0U || rlp_http_room_for_two()) && esp_get_free_heap_size() >= DL_HEAP &&
           heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) >= DL_HEAP_BLOCK;
}

void rlp_dl_tick(void) {
    if (!s_lock) return;
    lock();
    const bool want = count(RLP_DL_WAITING) > 0U && count(RLP_DL_RUNNING) < RLP_DL_PARALLEL;
    unlock();
    if (!want || !may_start()) return;
    lock();
    /* One per call: the next one sees how much memory this one takes. */
    for (uint8_t i = 0; i < s_n; ++i) {
        dl_t *d = s_q[i];
        if (d->state != RLP_DL_WAITING) continue;
        d->state = RLP_DL_RUNNING;
        if (xTaskCreate(dl_task, "app_dl", DL_STACK, d, 3, NULL) != pdPASS) d->state = RLP_DL_WAITING;
        break;
    }
    unlock();
}

/* ---- interface ---- */
void rlp_dl_init(void) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    DIR *dir = rlp_storage_sd_available() ? opendir(RLP_FW_DIR) : NULL;
    if (!dir) return;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        const size_t n = strlen(ent->d_name);
        if (n < 9U || n > 90U) continue;
        const char *end = ent->d_name + n - 9U;
        if (strcmp(end, ".bin.part") != 0 && strcmp(end, ".src.part") != 0) continue;
        char path[RLP_FW_PATH_MAX];
        snprintf(path, sizeof(path), RLP_FW_DIR "/%.90s", ent->d_name);
        unlink(path);
    }
    closedir(dir);
}

esp_err_t rlp_dl_add(const char *url, const char *name, const rlp_inst_origin_t *from) {
    if (!s_lock || !url || strncmp(url, "https://", 8) != 0 || strlen(url) > RLP_INST_URL_MAX) return ESP_ERR_INVALID_ARG;
    if (!rlp_storage_sd_available()) return ESP_ERR_NOT_FOUND;
    dl_t *d = calloc(1, sizeof(*d));
    if (!d) return ESP_ERR_NO_MEM;
    snprintf(d->url, sizeof(d->url), "%s", url);
    snprintf(d->name, sizeof(d->name), "%.63s", name && name[0] ? name : "app");
    for (char *p = d->name; *p; ++p) if ((unsigned char)*p < 0x20U || *p == 0x7F) *p = ' ';
    if (from) d->from = *from;

    rlp_inst_status_t ist;
    rlp_inst_get_status(&ist);
    esp_err_t err = ist.busy && strcmp(ist.name, d->name) == 0 ? ESP_ERR_INVALID_STATE : ESP_OK;
    lock();
    for (uint8_t i = 0; i < s_n && err == ESP_OK; ++i) {
        if (strcmp(s_q[i]->url, d->url) != 0) continue;
        if (s_q[i]->state <= RLP_DL_RUNNING) err = ESP_ERR_INVALID_STATE;
        else drop(i--); /* Finished before: the new one takes its place */
    }
    for (uint8_t i = 0; i < s_n && s_n >= RLP_DL_MAX; ++i) {
        if (s_q[i]->state == RLP_DL_DONE) drop(i--);
    }
    if (err == ESP_OK && s_n >= RLP_DL_MAX) err = ESP_ERR_NO_MEM;
    if (err == ESP_OK) {
        pick_path(d->name, d->from.fid, d->dst);
        snprintf(d->tmp, sizeof(d->tmp), "%s.part", d->dst);
        d->id = s_next_id++;
        s_q[s_n++] = d;
    }
    unlock();
    if (err != ESP_OK) free(d);
    return err;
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
        out[i].total_kb = d->total / 1024U;
        snprintf(out[i].name, sizeof(out[i].name), "%s", d->name);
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
    }
    unlock();
}

esp_err_t rlp_dl_retry(uint16_t id) {
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    lock();
    const int i = find(id);
    const bool ok = i >= 0 && s_q[i]->state == RLP_DL_FAILED;
    if (ok) {
        dl_t *d = s_q[i];
        pick_path(d->name, d->from.fid, d->dst);
        snprintf(d->tmp, sizeof(d->tmp), "%s.part", d->dst);
        d->state = RLP_DL_WAITING;
        d->got = d->total = 0U;
        d->told = d->seen = false;
        d->msg[0] = '\0';
    }
    unlock();
    return ok ? ESP_OK : ESP_ERR_NOT_FOUND;
}

void rlp_dl_clear_ended(void) {
    if (!s_lock) return;
    lock();
    for (uint8_t i = s_n; i-- > 0U;) if (s_q[i]->state >= RLP_DL_DONE) drop(i);
    unlock();
}

void rlp_dl_cancel_all(void) {
    if (!s_lock) return;
    lock();
    for (uint8_t i = s_n; i-- > 0U;) {
        if (s_q[i]->state == RLP_DL_RUNNING) s_q[i]->stop = true;
        else drop(i);
    }
    unlock();
    for (int i = 0; i < 220 && rlp_dl_running() > 0U; ++i) vTaskDelay(pdMS_TO_TICKS(50));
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
        snprintf(msg, cap, "%.28s: %s", d->name, d->state == RLP_DL_DONE ? "on the card" : d->msg);
    }
    unlock();
    return got;
}
