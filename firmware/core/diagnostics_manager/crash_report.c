#include "diagnostics_manager/crash_report.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "app_manager/app_install.h"
#include "diagnostics_manager/crash_logic.h"
#include "esp_attr.h"
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#include "esp_private/panic_internal.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hardware_manager/hardware_manager.h"
#include "logging_manager/logging_manager.h"
#include "rlp_version.h"
#include "storage_manager/storage_manager.h"
#include "update_manager/update_manager.h"
#include "xtensa_context.h"

#define LAST_FILE "/storage/crash.txt"
#define CARD_DIR  "/sdcard/overseer"
#define CARD_FILE CARD_DIR "/crash.txt"
#define CARD_MAX  32768L /* Then the list starts again */

static RTC_NOINIT_ATTR rlp_crash_rec_t s_rec; /* Keeps its content over a restart, not over a power cut */
static char s_version[32];
static bool s_new, s_app, s_has;

void rlp_crash_init(void) {
    snprintf(s_version, sizeof(s_version), "%s (%s)", RLP_FW_VERSION, rlp_build_commit());
}

/* ---- in the crash: no memory, no locks, no files ---- */
static void copy(char *out, size_t cap, const char *in) {
    size_t n = 0;
    while (in && in[n] != '\0' && n + 1U < cap) {
        out[n] = in[n] == '\n' || in[n] == '\r' ? ' ' : in[n];
        n++;
    }
    out[n] = '\0';
}

static void note(const panic_info_t *info) {
    const XtExcFrame *x = info->frame;
    memset(&s_rec, 0, sizeof(s_rec));
    copy(s_rec.version, sizeof(s_rec.version), s_version);
    const char *why = g_panic_abort ? g_panic_abort_details : info->reason;
    copy(s_rec.why, sizeof(s_rec.why), why ? why : info->description ? info->description : "unknown");
    const TaskHandle_t t = xTaskGetCurrentTaskHandleForCore(info->core);
    copy(s_rec.task, sizeof(s_rec.task), t ? pcTaskGetName(t) : "start");
    s_rec.core = (uint32_t)info->core;
    s_rec.uptime_s = (uint32_t)(esp_timer_get_time() / 1000000);
    if (x) {
        s_rec.pc = esp_cpu_process_stack_pc(x->pc);
        s_rec.addr = g_panic_abort ? 0U : x->excvaddr;
        esp_backtrace_frame_t f = { .pc = x->pc, .sp = x->a1, .next_pc = x->a0, .exc_frame = x };
        for (size_t i = 0; i < RLP_CRASH_DEPTH; ++i) {
            s_rec.trace[i] = esp_cpu_process_stack_pc(f.pc);
            if (f.next_pc == 0U || !esp_backtrace_get_next_frame(&f)) break;
        }
    }
    rlp_crash_seal(&s_rec);
}

void __real_esp_panic_handler(panic_info_t *info);
void __wrap_esp_panic_handler(panic_info_t *info);
void __wrap_esp_panic_handler(panic_info_t *info) {
    static bool s_noted; /* A crash in here, too, or on the other core: straight on to the restart */
    if (!s_noted) {
        s_noted = true;
        note(info);
    }
    __real_esp_panic_handler(info);
}

/* ---- at the next start ---- */
static bool put(const char *path, const char *mode, const char *text) {
    FILE *f = fopen(path, mode);
    if (!f) return false;
    const bool ok = fputs(text, f) >= 0;
    return fclose(f) == 0 && ok;
}

static void save(const char *text) {
    s_new = true;
    if (put(LAST_FILE, "wb", text)) s_has = true;
    if (!rlp_storage_sd_available()) return;
    struct stat st;
    if (stat(CARD_DIR, &st) != 0) mkdir(CARD_DIR, 0755);
    const bool more = stat(CARD_FILE, &st) == 0 && st.st_size < CARD_MAX;
    if (more) put(CARD_FILE, "ab", "\n");
    put(CARD_FILE, more ? "ab" : "wb", text);
}

void rlp_crash_check(void) {
    struct stat st;
    s_has = stat(LAST_FILE, &st) == 0;
    const rlp_crash_rec_t rec = s_rec;
    memset(&s_rec, 0, sizeof(s_rec)); /* First: if this crashes, it does not do it again and again */

    char when[24] = "", text[RLP_CRASH_TEXT_MAX];
    const time_t now = time(NULL);
    struct tm tm;
    if (now > 1700000000 && localtime_r(&now, &tm)) strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &tm);

    const esp_reset_reason_t r = esp_reset_reason();
    const char *reset = rlp_hw_reset_reason_str(r);
    if (rlp_crash_valid(&rec)) {
        rlp_log_event(RLP_LOG_ERR, "crash", "%.40s in task %s at 0x%08lx", rec.why, rec.task, (unsigned long)rec.pc);
        rlp_crash_format(&rec, when, text, sizeof(text));
    } else if (rlp_update_get_status()->app_crashed) {
        char name[64] = "?";
        rlp_inst_app_name(name, sizeof(name));
        s_app = true;
        const bool power = r == ESP_RST_BROWNOUT, crash = r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT;
        rlp_log_event(RLP_LOG_ERR, "crash", "App %.40s: last restart %s", name, reset);
        snprintf(text, sizeof(text), "App %s was stopped%s%s\nWhy: it restarted again and again in a short time\nLast restart: %s, %s\n",
                 name, when[0] ? " on " : "", when, reset,
                 power ? "the voltage was too low: try another cable or power supply"
                 : crash ? "the app crashed or hung" : "the app asked for it, so look for its message on USB");
    } else if (r == ESP_RST_BROWNOUT) {
        rlp_log_event(RLP_LOG_ERR, "crash", "The voltage was too low");
        snprintf(text, sizeof(text), "The board restarted%s%s\nWhy: the voltage was too low for a moment. Try another cable or power supply\n",
                 when[0] ? " on " : "", when);
    } else {
        return; /* A crash without a note was in an app, and OverSeer came back by the way that was asked for */
    }
    save(text);
}

bool rlp_crash_new(bool *app) {
    if (app) *app = s_app;
    return s_new;
}

bool rlp_crash_has(void) { return s_has; }

size_t rlp_crash_read(char *out, size_t cap) {
    FILE *f = s_has ? fopen(LAST_FILE, "rb") : NULL;
    const size_t n = f ? fread(out, 1, cap - 1U, f) : 0U;
    if (f) fclose(f);
    out[n] = '\0';
    return n;
}

void rlp_crash_clear(void) {
    unlink(LAST_FILE);
    if (rlp_storage_sd_available()) unlink(CARD_FILE);
    s_has = s_new = false;
}
