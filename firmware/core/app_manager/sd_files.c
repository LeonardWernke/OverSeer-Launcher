#include "app_manager/sd_files.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "app_manager/sd_files_logic.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logging_manager/logging_manager.h"
#include "storage_manager/fast_read.h"
#include "storage_manager/launcher_backup.h"
#include "storage_manager/storage_manager.h"
#include "update_manager/update_manager.h"

#define RLP_FM_MAX_DEPTH  12U
#define RLP_FM_CHUNK_SIZE 4096U
#define RLP_FM_TASK_STACK 6144U
#define RLP_FM_LIST_CAP   128U

typedef enum {
    FM_JOB_COPY = 0,
    FM_JOB_MOVE,
    FM_JOB_DELETE,
} fm_job_kind_t;

typedef struct {
    fm_job_kind_t kind;
    char          src[RLP_FM_PATH_MAX + 1U];
    char          dst[RLP_FM_PATH_MAX + 1U];
} fm_job_t;

static portMUX_TYPE      s_init_mux = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t s_lock = NULL;
static rlp_fm_status_t   s_status;
static volatile bool     s_cancel = false;

static void ensure_lock(void) {
    if (s_lock) return;
    SemaphoreHandle_t m = xSemaphoreCreateMutex();
    portENTER_CRITICAL(&s_init_mux);
    if (!s_lock) {
        s_lock = m;
        m = NULL;
    }
    portEXIT_CRITICAL(&s_init_mux);
    if (m) vSemaphoreDelete(m);
}

static void set_status(bool busy, uint8_t pct, esp_err_t err, const char *msg) {
    ensure_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.busy = busy;
    s_status.pct = pct;
    s_status.last_err = err;
    if (msg) snprintf(s_status.msg, sizeof(s_status.msg), "%.63s", msg);
    xSemaphoreGive(s_lock);
}

bool rlp_fm_path_ok(const char *path) {
    return rlp_fml_path_ok(path);
}

typedef struct {
    bool is_dir;
    char name[RLP_FM_NAME_MAX + 1U];
} fm_sort_item_t;

static int sort_item_cmp(const void *pa, const void *pb) {
    const fm_sort_item_t *a = (const fm_sort_item_t *)pa;
    const fm_sort_item_t *b = (const fm_sort_item_t *)pb;
    return rlp_fml_cmp_entries(a->is_dir, a->name, b->is_dir, b->name);
}

size_t rlp_fm_list(const char *dir, size_t first, rlp_fm_entry_t *out,
                   size_t max, bool only_bin, size_t *total) {
    if (total) *total = 0;
    if (!rlp_fml_path_ok(dir) || !rlp_storage_sd_available()) return 0;

    DIR *d = opendir(dir);
    if (!d) return 0;

    fm_sort_item_t *items = NULL;
    size_t cap = 0;
    size_t count = 0;
    size_t total_seen = 0;
    char *full = (char *)malloc(RLP_FM_PATH_MAX + 1U);
    if (!full) {
        closedir(d);
        return 0;
    }

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (!rlp_fml_name_ok(ent->d_name)) continue;
        if (!rlp_fml_join(dir, ent->d_name, full, RLP_FM_PATH_MAX + 1U)) continue;

        bool is_dir = (ent->d_type == DT_DIR);
        if (ent->d_type == DT_UNKNOWN) {
            struct stat st;
            if (stat(full, &st) != 0) continue;
            is_dir = S_ISDIR(st.st_mode);
        }
        if (only_bin && !is_dir && !rlp_fml_is_bin(ent->d_name)) continue;

        if (total_seen == RLP_FM_LIST_CAP) break; /* Longer folders are cut here */
        total_seen++;
        if (out && max > 0 && count < RLP_FM_LIST_CAP) {
            if (count == cap) {
                size_t ncap = cap ? cap * 2U : 32U;
                if (ncap > RLP_FM_LIST_CAP) ncap = RLP_FM_LIST_CAP;
                fm_sort_item_t *ni = (fm_sort_item_t *)realloc(items, ncap * sizeof(*items));
                if (!ni) continue;
                items = ni;
                cap = ncap;
            }
            items[count].is_dir = is_dir;
            snprintf(items[count].name, sizeof(items[count].name), "%.95s", ent->d_name);
            count++;
        }
    }
    closedir(d);

    if (total) *total = total_seen;
    size_t copied = 0;
    if (out && max > 0 && items && first < count) {
        qsort(items, count, sizeof(*items), sort_item_cmp);
        size_t end = first + max;
        if (end > count) end = count;
        for (size_t i = first; i < end; ++i) {
            rlp_fm_entry_t *e = &out[copied];
            memset(e, 0, sizeof(*e));
            memcpy(e->name, items[i].name, sizeof(e->name));
            e->is_dir = items[i].is_dir;
            if (!e->is_dir && rlp_fml_join(dir, e->name, full, RLP_FM_PATH_MAX + 1U)) {
                struct stat st;
                if (stat(full, &st) == 0 && st.st_size > 0) {
                    e->size = (uint32_t)st.st_size;
                }
            }
            copied++;
        }
    }

    free(items);
    free(full);
    return copied;
}

esp_err_t rlp_fm_mkdir(const char *path) {
    if (!rlp_fml_path_ok(path) || strcmp(path, "/sdcard") == 0) return ESP_ERR_INVALID_ARG;
    if (!rlp_storage_sd_available()) return ESP_ERR_NOT_FOUND;
    return (mkdir(path, 0755) == 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t rlp_fm_rename(const char *from, const char *to) {
    if (!rlp_fml_path_ok(from) || !rlp_fml_path_ok(to)) return ESP_ERR_INVALID_ARG;
    if (strcmp(from, "/sdcard") == 0 || strcmp(to, "/sdcard") == 0) return ESP_ERR_INVALID_ARG;
    if (rlp_fml_is_inside(from, to) && strcmp(from, to) != 0) return ESP_ERR_INVALID_ARG;
    if (!rlp_storage_sd_available()) return ESP_ERR_NOT_FOUND;
    return (rename(from, to) == 0) ? ESP_OK : ESP_FAIL;
}

static esp_err_t copy_one_file(const char *src, const char *dst, uint8_t *buf,
                               uint64_t total_b, uint64_t *done_b) {
    char *tmp = (char *)malloc(RLP_FM_PATH_MAX + 6U);
    if (!tmp) return ESP_ERR_NO_MEM;
    snprintf(tmp, RLP_FM_PATH_MAX + 6U, "%s.part", dst);

    FILE *in = rlp_open_fast(src);
    if (!in) { free(tmp); return ESP_ERR_NOT_FOUND; }
    FILE *out = fopen(tmp, "wb");
    if (!out) { fclose(in); free(tmp); return ESP_FAIL; }

    esp_err_t err = ESP_OK;
    size_t r;
    while ((r = fread(buf, 1, RLP_FM_CHUNK_SIZE, in)) > 0) {
        if (s_cancel) { err = ESP_ERR_INVALID_STATE; break; }
        if (fwrite(buf, 1, r, out) != r) { err = ESP_FAIL; break; }
        *done_b += r;
        if (total_b > 0) {
            uint8_t pct = (uint8_t)((*done_b * 100ULL) / total_b);
            if (pct > 99) pct = 99;
            set_status(true, pct, ESP_OK, "Copying...");
        }
    }
    if (ferror(in)) err = ESP_FAIL;
    bool flush_ok = (fflush(out) == 0);
    bool close_ok = (fclose(out) == 0);
    fclose(in);

    if (err == ESP_OK && (!flush_ok || !close_ok)) err = ESP_FAIL;
    if (err == ESP_OK) {
        unlink(dst);
        if (rename(tmp, dst) != 0) err = ESP_FAIL;
    }
    if (err != ESP_OK) unlink(tmp);
    free(tmp);
    return err;
}

typedef enum { WALK_SIZE = 0, WALK_COPY, WALK_DELETE } fm_walk_t;

static bool path_push(char *path, const char *name) {
    size_t a = strlen(path), b = strlen(name);
    if (a + 1U + b > RLP_FM_PATH_MAX) return false;
    path[a] = '/';
    memcpy(path + a + 1U, name, b + 1U);
    return true;
}

static void path_pop(char *path) {
    char *slash = strrchr(path, '/');
    if (slash) *slash = '\0';
}

static esp_err_t walk_file(fm_walk_t op, const char *src, const char *dst, uint32_t size,
                           uint8_t *buf, uint64_t total_b, uint64_t *done_b) {
    if (op == WALK_COPY) return copy_one_file(src, dst, buf, total_b, done_b);
    if (op == WALK_DELETE) return unlink(src) == 0 ? ESP_OK : ESP_FAIL;
    *done_b += size;
    return ESP_OK;
}

/* Depth first, one open folder per level. src and dst are path buffers of full length. */
static esp_err_t walk_tree(fm_walk_t op, char *src, char *dst, uint8_t *buf,
                           uint64_t total_b, uint64_t *done_b) {
    struct stat st;
    if (stat(src, &st) != 0) return ESP_ERR_NOT_FOUND;
    if (!S_ISDIR(st.st_mode)) return walk_file(op, src, dst, (uint32_t)st.st_size, buf, total_b, done_b);

    DIR *dirs[RLP_FM_MAX_DEPTH] = {0};
    int top = 0;
    esp_err_t err = ESP_OK;
    if (op == WALK_COPY && mkdir(dst, 0755) != 0) return ESP_FAIL;
    dirs[0] = opendir(src);
    if (!dirs[0]) return ESP_FAIL;

    while (top >= 0 && err == ESP_OK) {
        if (s_cancel) { err = ESP_ERR_INVALID_STATE; break; }
        struct dirent *ent = readdir(dirs[top]);
        if (!ent) {
            closedir(dirs[top]);
            dirs[top--] = NULL;
            if (op == WALK_DELETE && rmdir(src) != 0) { err = ESP_FAIL; break; }
            path_pop(src);
            if (op == WALK_COPY) path_pop(dst);
            continue;
        }
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        if (!path_push(src, ent->d_name)) { err = ESP_ERR_INVALID_SIZE; break; }
        if (op == WALK_COPY && !path_push(dst, ent->d_name)) { err = ESP_ERR_INVALID_SIZE; break; }
        if (stat(src, &st) != 0) { err = ESP_FAIL; break; }
        if (S_ISDIR(st.st_mode)) {
            if (top + 1 >= (int)RLP_FM_MAX_DEPTH) { err = ESP_ERR_INVALID_SIZE; break; }
            if (op == WALK_COPY && mkdir(dst, 0755) != 0) { err = ESP_FAIL; break; }
            dirs[top + 1] = opendir(src);
            if (!dirs[top + 1]) { err = ESP_FAIL; break; }
            top++;
            continue;
        }
        err = walk_file(op, src, dst, (uint32_t)st.st_size, buf, total_b, done_b);
        path_pop(src);
        if (op == WALK_COPY) path_pop(dst);
    }
    for (int i = 0; i < (int)RLP_FM_MAX_DEPTH; ++i) {
        if (dirs[i]) closedir(dirs[i]);
    }
    return err;
}

/* walk_tree changes the paths while it works, so it gets copies. */
static esp_err_t run_walk(fm_walk_t op, const char *from, const char *to, uint64_t total_b, uint64_t *done_b) {
    char *src = (char *)malloc((RLP_FM_PATH_MAX + 1U) * 2U);
    uint8_t *buf = (op == WALK_COPY) ? (uint8_t *)malloc(RLP_FM_CHUNK_SIZE) : NULL;
    esp_err_t err = ESP_ERR_NO_MEM;
    if (src && (op != WALK_COPY || buf)) {
        char *dst = src + RLP_FM_PATH_MAX + 1U;
        snprintf(src, RLP_FM_PATH_MAX + 1U, "%s", from);
        snprintf(dst, RLP_FM_PATH_MAX + 1U, "%s", to ? to : "");
        *done_b = 0;
        err = walk_tree(op, src, dst, buf, total_b, done_b);
    }
    free(buf);
    free(src);
    return err;
}

static void fm_task(void *arg) {
    fm_job_t *job = (fm_job_t *)arg;
    esp_err_t err = ESP_OK;
    const char *msg = "Done";
    uint64_t done_b = 0;
    struct stat st;

    if (job->kind != FM_JOB_DELETE && stat(job->dst, &st) == 0) {
        err = ESP_ERR_INVALID_ARG;
        msg = "Name already used there";
    } else if (job->kind == FM_JOB_DELETE) {
        set_status(true, 10, ESP_OK, "Deleting...");
        bool is_fw_file = strncmp(job->src, "/sdcard/firmware/", 17) == 0 &&
                          rlp_fml_is_bin(job->src) &&
                          stat(job->src, &st) == 0 && S_ISREG(st.st_mode);
        err = run_walk(WALK_DELETE, job->src, NULL, 0, &done_b);
        if (err == ESP_OK && is_fw_file) {
            char side[RLP_FM_PATH_MAX + 5U];
            if (snprintf(side, sizeof(side), "%s.src", job->src) < (int)sizeof(side)) unlink(side);
            if (snprintf(side, sizeof(side), "%s.sig", job->src) < (int)sizeof(side)) unlink(side);
        }
        msg = (err == ESP_OK) ? "Deleted"
            : (err == ESP_ERR_INVALID_STATE) ? "Cancelled"
            : (err == ESP_ERR_INVALID_SIZE) ? "Folder too deep"
            : "Delete failed";
    } else if (job->kind == FM_JOB_MOVE && rename(job->src, job->dst) == 0) {
        err = ESP_OK;
        msg = "Moved";
    } else {
        set_status(true, 0, ESP_OK, "Checking size...");
        uint64_t need = 0, total_b = 0, free_b = 0;
        err = run_walk(WALK_SIZE, job->src, NULL, 0, &need);
        if (err == ESP_OK && esp_vfs_fat_info("/sdcard", &total_b, &free_b) == ESP_OK &&
            need > free_b) {
            err = ESP_ERR_NO_MEM;
            msg = "Not enough SD space";
        }
        if (err == ESP_OK) {
            err = run_walk(WALK_COPY, job->src, job->dst, need, &done_b);
            if (err == ESP_OK && job->kind == FM_JOB_MOVE) {
                set_status(true, 99, ESP_OK, "Removing source...");
                err = run_walk(WALK_DELETE, job->src, NULL, 0, &done_b);
            }
            msg = (err == ESP_OK) ? (job->kind == FM_JOB_MOVE ? "Moved" : "Copied")
                : (err == ESP_ERR_INVALID_STATE) ? "Cancelled"
                : (err == ESP_ERR_INVALID_SIZE) ? "Folder too deep"
                : "Copy failed";
        } else if (err == ESP_ERR_INVALID_SIZE) {
            msg = "Folder too deep";
        } else if (err != ESP_ERR_NO_MEM) {
            msg = "Cannot read source";
        }
    }

    rlp_log_event(err == ESP_OK ? RLP_LOG_INFO : RLP_LOG_WARN, "fm",
                  "Job %d %s: %s", (int)job->kind, job->src, msg);
    set_status(false, err == ESP_OK ? 100 : 0, err, msg);
    rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
    free(job);
    vTaskDelete(NULL);
}

static esp_err_t start_job(fm_job_kind_t kind, const char *src, const char *dst) {
    ensure_lock();
    if (!rlp_storage_sd_available()) return ESP_ERR_NOT_FOUND;
    if (!rlp_launcher_bkp_yield() || !rlp_update_claim_op(RLP_FLASH_OP_SD_CARD)) {
        return ESP_ERR_INVALID_STATE;
    }

    fm_job_t *job = (fm_job_t *)calloc(1, sizeof(*job));
    if (!job) {
        rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
        return ESP_ERR_NO_MEM;
    }
    job->kind = kind;
    snprintf(job->src, sizeof(job->src), "%.200s", src);
    if (dst) snprintf(job->dst, sizeof(job->dst), "%.200s", dst);

    s_cancel = false;
    set_status(true, 0, ESP_OK, "Starting...");
    if (xTaskCreate(fm_task, "sd_fm", RLP_FM_TASK_STACK, job, 4, NULL) != pdPASS) {
        set_status(false, 0, ESP_ERR_NO_MEM, "Task start err");
        rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
        free(job);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t rlp_fm_start_copy(const char *from, const char *to_dir, bool move) {
    if (!rlp_fml_path_ok(from) || !rlp_fml_path_ok(to_dir)) return ESP_ERR_INVALID_ARG;
    if (strcmp(from, "/sdcard") == 0) return ESP_ERR_INVALID_ARG;
    char dst[RLP_FM_PATH_MAX + 1U];
    if (!rlp_fml_join(to_dir, rlp_fml_basename(from), dst, sizeof(dst))) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (rlp_fml_is_inside(from, dst)) return ESP_ERR_INVALID_ARG;
    return start_job(move ? FM_JOB_MOVE : FM_JOB_COPY, from, dst);
}

esp_err_t rlp_fm_start_delete(const char *path) {
    if (!rlp_fml_path_ok(path) || strcmp(path, "/sdcard") == 0) return ESP_ERR_INVALID_ARG;
    return start_job(FM_JOB_DELETE, path, NULL);
}

void rlp_fm_cancel(void) {
    s_cancel = true;
}

void rlp_fm_get_status(rlp_fm_status_t *out) {
    if (!out) return;
    ensure_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_lock);
}
