#include "storage_manager/usb_files.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "board.h"
#include "driver/uart.h"
#include "app_manager/sd_files.h"
#include "esp_intr_alloc.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "hal/uart_ll.h"
#include "hardware_manager/hardware_manager.h"
#include "logging_manager/logging_manager.h"
#include "sdkconfig.h"
#include "soc/uart_periph.h"
#include "storage_manager/fast_read.h"
#include "storage_manager/launcher_backup.h"
#include "storage_manager/storage_manager.h"
#include "storage_manager/usb_frame.h"
#include "system_manager/destruct.h"
#include "system_manager/system_manager.h"
#include "update_manager/update_manager.h"
#include "vault/vault.h"
#include "vault/vault_board.h"
#include "rlp_version.h"
#if CONFIG_IDF_TARGET_ESP32S3
#include "hal/usb_serial_jtag_ll.h"
#endif

#define PORT      UART_NUM_0
#define SLOW      115200U
#define FAST_MAX  921600U
#define SILENT_US 90000000LL /* The browser lets a page in the background run only once a minute */
#define SPEED_US  3000000LL /* Nothing readable at a new speed: back to the slow one */
#define ON_PAGE   16U

/* First byte of an answer */
enum { A_OK = 0, A_NO = 1, A_WAIT = 2 };

typedef struct {
    rlp_usbf_rx_t rx;
    uint8_t in[RLP_USBF_MAX], out[RLP_USBF_MAX];
    size_t   out_len;
    int      last; /* Number of the last packet, -1: none */
    bool     by_chip, untried; /* Nothing came yet at this speed */
    uint32_t speed;
    char     path[RLP_FM_PATH_MAX + 1U], to[RLP_FM_PATH_MAX + 1U], part[RLP_FM_PATH_MAX + 6U];
    char     open[RLP_FM_PATH_MAX + 1U];
    FILE    *get, *put;
    uint32_t put_size, put_at, put_crc;
} ses_t;

static volatile rlp_usbf_state_t s_state;
static volatile bool             s_stop, s_running;

rlp_usbf_state_t rlp_usbf_state(void) { return s_state; }
void rlp_usbf_allow(bool yes) { if (s_state == RLP_USBF_ASKING) s_state = yes ? RLP_USBF_ON : RLP_USBF_REFUSED; }
void rlp_usbf_stop(void) { s_stop = true; }

static bool shut(void) {
    rlp_destruct_status_t d;
    rlp_destruct_get(&d);
    return d.locked || d.grace || rlp_vault_locked() || !rlp_vault_net_ok() || rlp_sys_get_state() != RLP_SYS_RUNNING;
}

/* ---- The line. A board without a screen has the driver of ESP-IDF for its console. With a screen nothing else needs
 * it, and it takes 8 KB: this little one only listens. ---- */
#if CONFIG_RLP_HEADLESS
static bool line_open(void) { return true; }
static void line_close(void) {}

static int port_read(uint8_t *to, size_t max) {
    size_t there = 0;
    uart_get_buffered_data_len(PORT, &there);
    return uart_read_bytes(PORT, to, there == 0U ? 1U : there < max ? there : max, pdMS_TO_TICKS(20));
}

static void port_write(const uint8_t *d, size_t n) { uart_write_bytes(PORT, d, n); }
#else
#define EARS (UART_INTR_RXFIFO_FULL | UART_INTR_RXFIFO_TOUT | UART_INTR_RXFIFO_OVF)

static StreamBufferHandle_t s_heard;
static intr_handle_t        s_intr;

static void on_bytes(void *arg) {
    (void)arg;
    uart_dev_t *hw = UART_LL_GET_HW(PORT);
    BaseType_t woken = pdFALSE;
    uint8_t b[64];
    uint32_t n;
    while ((n = uart_ll_get_rxfifo_len(hw)) > 0U) {
        if (n > sizeof(b)) n = sizeof(b);
        uart_ll_read_rxfifo(hw, b, n);
        xStreamBufferSendFromISR(s_heard, b, n, &woken); /* Too much: the check of the packet finds it */
    }
    uart_ll_clr_intsts_mask(hw, EARS);
    if (woken == pdTRUE) portYIELD_FROM_ISR();
}

static bool line_open(void) {
    uart_dev_t *hw = UART_LL_GET_HW(PORT);
    s_heard = xStreamBufferCreate(1024, 1);
    if (!s_heard) return false;
    uart_ll_disable_intr_mask(hw, UINT32_MAX);
    uart_ll_set_rxfifo_full_thr(hw, 48);
    uart_ll_set_rx_tout(hw, 10);
    uart_ll_clr_intsts_mask(hw, UINT32_MAX);
    if (esp_intr_alloc(uart_periph_signal[PORT].irq, 0, on_bytes, NULL, &s_intr) != ESP_OK) {
        vStreamBufferDelete(s_heard);
        return false;
    }
    uart_ll_ena_intr_mask(hw, EARS);
    return true;
}

static void line_close(void) {
    uart_ll_disable_intr_mask(UART_LL_GET_HW(PORT), UINT32_MAX);
    esp_intr_free(s_intr);
    vStreamBufferDelete(s_heard);
}

static int port_read(uint8_t *to, size_t max) { return (int)xStreamBufferReceive(s_heard, to, max, pdMS_TO_TICKS(20)); }

static void port_write(const uint8_t *d, size_t n) {
    uart_dev_t *hw = UART_LL_GET_HW(PORT);
    while (n > 0U) {
        uint32_t k = uart_ll_get_txfifo_len(hw); /* So many still fit */
        if (k < 32U && k < n) {
            vTaskDelay(1); /* 1 ms: 92 of 128 bytes leave at the highest speed */
            continue;
        }
        if (k > n) k = (uint32_t)n;
        uart_ll_write_txfifo(hw, d, k);
        d += k;
        n -= k;
    }
}
#endif

static int line_read(ses_t *s, uint8_t *to, size_t max) {
#if CONFIG_IDF_TARGET_ESP32S3 /* The USB socket of the chip itself. It waits by itself, nothing gets lost. */
    if (usb_serial_jtag_ll_rxfifo_data_available()) {
        s->by_chip = true;
        return (int)usb_serial_jtag_ll_read_rxfifo(to, (uint32_t)max);
    }
    if (s->by_chip) {
        vTaskDelay(1);
        return 0;
    }
#endif
    return port_read(to, max);
}

static void line_write(const ses_t *s, const uint8_t *d, size_t n) {
#if CONFIG_IDF_TARGET_ESP32S3
    if (s->by_chip) {
        for (int idle = 0; n > 0U && idle < 200;) { /* 2 s: the computer is gone */
            const int k = usb_serial_jtag_ll_write_txfifo(d, (uint32_t)n);
            usb_serial_jtag_ll_txfifo_flush();
            d += k;
            n -= (size_t)k;
            idle = k > 0 ? 0 : idle + 1;
            if (n > 0U && k == 0) vTaskDelay(1);
        }
        return;
    }
#endif
    port_write(d, n);
}

/* ---- Answers. The content begins behind the first byte. ---- */

static uint8_t *room(ses_t *s) { return s->out + RLP_USBF_HEAD + 1U; }

static void reply(ses_t *s, uint8_t how, size_t len) {
    s->out[RLP_USBF_HEAD] = how;
    s->out_len = rlp_usbf_pack(s->out, (uint8_t)(s->in[2] | 0x80U), s->in[3], len + 1U);
}

static void yes(ses_t *s) { reply(s, A_OK, 0); }

static void no(ses_t *s, const char *why) {
    const size_t n = strlen(why);
    memcpy(room(s), why, n);
    reply(s, A_NO, n);
}

static void done(ses_t *s, esp_err_t err, const char *bad) {
    if (err == ESP_OK) yes(s);
    else no(s, err == ESP_ERR_INVALID_STATE ? "Another job is running. Wait for it" : bad);
}

/* A path from the content. Returns where the next one begins, NULL: not possible. */
static const uint8_t *take_path(ses_t *s, const uint8_t *p, char *to) {
    const uint8_t *end = s->in + RLP_USBF_HEAD + s->rx.len;
    size_t n = 0;
    while (p + n < end && p[n]) ++n;
    if (n == 0U || n > RLP_FM_PATH_MAX) return NULL;
    memcpy(to, p, n);
    to[n] = '\0';
    if (!rlp_fm_path_ok(to)) return NULL;
    return p + n < end ? p + n + 1U : end;
}

static void close_get(ses_t *s) {
    if (s->get) fclose(s->get);
    s->get = NULL;
    s->open[0] = '\0';
}

static void drop_put(ses_t *s) {
    if (!s->put) return;
    fclose(s->put);
    s->put = NULL;
    unlink(s->part);
    rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
}

/* ---- Orders ---- */

static void on_hello(ses_t *s) {
    if (s_state == RLP_USBF_ASKING) return reply(s, A_WAIT, 0);
    uint64_t total = 0, left = 0;
    const bool card = rlp_storage_sd_available() && esp_vfs_fat_info("/sdcard", &total, &left) == ESP_OK;
    const int n = snprintf((char *)room(s), 200, "%s\n%s\n%lu\n%lu\n%d", RLP_FW_VERSION, g_board.id,
                           card ? (unsigned long)(total / 1024U) : 0UL, card ? (unsigned long)(left / 1024U) : 0UL,
                           RLP_HAS_APP_FIX ? 1 : 0); /* Wants the file of app_manager/parts.h */
    reply(s, A_OK, (size_t)n);
}

static void on_list(ses_t *s, const uint8_t *p) {
    if (s->rx.len < 3U || !take_path(s, p + 2, s->path)) return no(s, "This name is not possible");
    rlp_fm_entry_t *e = calloc(ON_PAGE, sizeof(*e));
    if (!e) return no(s, "Not enough memory. Try again");
    size_t total = 0;
    const size_t n = rlp_fm_list(s->path, (size_t)(p[0] | p[1] << 8), e, ON_PAGE, false, &total);
    uint8_t *o = room(s);
    rlp_usbf_put32(o, (uint32_t)total);
    size_t at = 4;
    for (size_t i = 0; i < n; ++i) { /* 16 of the longest names take 1616 bytes */
        const size_t len = strlen(e[i].name) + 1U;
        o[at] = e[i].is_dir ? 1U : 0U;
        rlp_usbf_put32(o + at + 1U, e[i].size);
        memcpy(o + at + 5U, e[i].name, len);
        at += 5U + len;
    }
    free(e);
    reply(s, A_OK, at);
}

static void on_get(ses_t *s, const uint8_t *p) {
    if (s->rx.len < 5U || !take_path(s, p + 4, s->path)) return no(s, "This name is not possible");
    if (!s->get || strcmp(s->path, s->open) != 0) {
        close_get(s);
        s->get = rlp_open_fast(s->path);
        if (!s->get) return no(s, "This file cannot be read");
        strcpy(s->open, s->path);
    }
    struct stat st;
    const uint32_t at = rlp_usbf_u32(p);
    uint8_t *o = room(s);
    if (fstat(fileno(s->get), &st) != 0 || (ftell(s->get) != (long)at && fseek(s->get, (long)at, SEEK_SET) != 0)) {
        close_get(s);
        return no(s, "This file cannot be read");
    }
    const size_t n = fread(o + 4, 1, RLP_USBF_DATA - 5U, s->get);
    if (ferror(s->get)) {
        close_get(s);
        return no(s, "This file cannot be read");
    }
    rlp_usbf_put32(o, (uint32_t)st.st_size);
    if (at + n >= (uint32_t)st.st_size) close_get(s);
    reply(s, A_OK, 4U + n);
}

static void on_put(ses_t *s, const uint8_t *p) {
    if (s->rx.len < 6U || !take_path(s, p + 5, s->path) || strcmp(s->path, "/sdcard") == 0) {
        return no(s, "This name is not possible");
    }
    drop_put(s);
    s->put_size = rlp_usbf_u32(p);
    struct stat st;
    uint64_t total = 0, left = 0;
    if (stat(s->path, &st) == 0 && (p[4] || S_ISDIR(st.st_mode))) return no(s, "This name is there already");
    if (esp_vfs_fat_info("/sdcard", &total, &left) == ESP_OK && s->put_size > left) return no(s, "Not enough space on the SD card");
    if (!rlp_launcher_bkp_yield() || !rlp_update_claim_op(RLP_FLASH_OP_SD_CARD)) return no(s, "Another job is running. Wait for it");
    snprintf(s->part, sizeof(s->part), "%s.part", s->path);
    s->put = fopen(s->part, "wb");
    if (!s->put) {
        rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
        return no(s, "The card does not take this file");
    }
    setvbuf(s->put, NULL, _IOFBF, RLP_FAST_FILE_BUF);
    s->put_at = s->put_crc = 0;
    yes(s);
}

static void on_data(ses_t *s, const uint8_t *p) {
    const size_t n = s->rx.len < 4U ? 0U : s->rx.len - 4U;
    if (!s->put || n == 0U || rlp_usbf_u32(p) != s->put_at || n > s->put_size - s->put_at) {
        drop_put(s);
        return no(s, "The upload was cut off");
    }
    if (fwrite(p + 4, 1, n, s->put) != n) {
        drop_put(s);
        return no(s, "Cannot write to the SD card");
    }
    s->put_at += (uint32_t)n;
    s->put_crc = rlp_usbf_crc(s->put_crc, p + 4, n);
    yes(s);
}

static void on_end(ses_t *s, const uint8_t *p) {
    if (!s->put || s->rx.len != 4U || s->put_at != s->put_size || rlp_usbf_u32(p) != s->put_crc) {
        drop_put(s);
        return no(s, "The upload was cut off");
    }
    bool ok = fflush(s->put) == 0;
    if (fclose(s->put) != 0) ok = false;
    s->put = NULL;
    if (ok) {
        if (strcmp(s->open, s->path) == 0) close_get(s);
        unlink(s->path);
        ok = rename(s->part, s->path) == 0;
    }
    if (!ok) unlink(s->part);
    rlp_update_release_op(RLP_FLASH_OP_SD_CARD);
    if (ok) yes(s);
    else no(s, "Cannot write to the SD card");
}

static void on_job(ses_t *s) {
    rlp_fm_status_t st;
    rlp_fm_get_status(&st);
    uint8_t *o = room(s);
    o[0] = st.busy;
    o[1] = st.pct;
    o[2] = st.last_err != ESP_OK;
    const size_t n = strnlen(st.msg, sizeof(st.msg));
    memcpy(o + 3, st.msg, n);
    reply(s, A_OK, 3U + n);
}

/* False: the end. */
static bool obey(ses_t *s) {
    const uint8_t *p = s->in + RLP_USBF_HEAD;
    const char what = (char)s->in[2];
    if (what == 'Q') {
        yes(s);
        return false;
    }
    if (s_state == RLP_USBF_REFUSED) {
        no(s, "Refused at the board");
        return false;
    }
    if (shut()) {
        no(s, "The board is locked");
        return false;
    }
    if (what == 'H') return on_hello(s), true;
    if (s_state != RLP_USBF_ON) return reply(s, A_WAIT, 0), true;
    if (what == 'S') { /* The caller changes it behind the answer */
        const uint32_t v = s->rx.len == 4U ? rlp_usbf_u32(p) : 0U;
        if (v < SLOW || v > FAST_MAX) no(s, "This speed is not possible");
        else yes(s);
        return true;
    }
    if (!rlp_storage_sd_available()) {
        drop_put(s);
        close_get(s);
        return no(s, "No SD card"), true;
    }
    const uint8_t *next;
    switch (what) {
    case 'L': on_list(s, p); break;
    case 'G': on_get(s, p); break;
    case 'P': on_put(s, p); break;
    case 'D': on_data(s, p); break;
    case 'E': on_end(s, p); break;
    case 'A': drop_put(s); close_get(s); yes(s); break;
    case 'J': on_job(s); break;
    case 'M': case 'X': case 'R': case 'C': case 'V':
        close_get(s);
        next = take_path(s, p, s->path);
        if (!next || strcmp(s->path, "/sdcard") == 0 || (what != 'M' && what != 'X' && !take_path(s, next, s->to))) {
            no(s, "This name is not possible");
        } else if (what == 'M') {
            done(s, rlp_fm_mkdir(s->path), "The folder cannot be made. Is the name there already?");
        } else if (what == 'R') {
            done(s, rlp_fm_rename(s->path, s->to), "The name cannot be changed. Is the new one there already?");
        } else if (what == 'X') {
            done(s, rlp_fm_start_delete(s->path), "This cannot be deleted");
        } else {
            done(s, rlp_fm_start_copy(s->path, s->to, what == 'V'), "This cannot be copied");
        }
        break;
    default: no(s, "This board does not know this order. Update OverSeer"); break;
    }
    return true;
}

static void set_speed(ses_t *s, uint32_t v) {
    for (int i = 0; i < 20 && !uart_ll_is_tx_idle(UART_LL_GET_HW(PORT)); ++i) vTaskDelay(1);
    vTaskDelay(1);
    uart_set_baudrate(PORT, v);
    s->speed = v;
    s->untried = v != SLOW;
}

static void task(void *arg) {
    ses_t *s = arg;
    int64_t heard = esp_timer_get_time();
    bool on = true;
    while (on && !s_stop && esp_timer_get_time() - heard < SILENT_US) {
        uint8_t chunk[64];
        const int got = line_read(s, chunk, sizeof(chunk));
        if (s->untried && esp_timer_get_time() - heard > SPEED_US) set_speed(s, SLOW);
        for (int i = 0; i < got && on; ++i) {
            const rlp_usbf_got_t g = rlp_usbf_feed(&s->rx, chunk[i]);
            if (g == RLP_USBF_MORE) continue;
            if (g == RLP_USBF_BAD) { /* Asks for it again, so that nobody has to wait */
                uint8_t again[RLP_USBF_HEAD + 4U];
                line_write(s, again, rlp_usbf_pack(again, 0xFFU, 0, 0));
                continue;
            }
            heard = esp_timer_get_time();
            s->untried = false;
            const bool same = s->in[3] == s->last; /* The answer got lost: the same one again, nothing is done twice */
            if (!same) on = obey(s);
            s->last = s->in[3];
            line_write(s, s->out, s->out_len);
            if (s->in[2] == 'S' && s->out[RLP_USBF_HEAD] == A_OK && !s->by_chip) set_speed(s, rlp_usbf_u32(s->in + RLP_USBF_HEAD));
        }
    }
    drop_put(s);
    close_get(s);
    if (s->speed != SLOW) set_speed(s, SLOW);
    line_close();
    free(s);
    rlp_log_event(RLP_LOG_INFO, "usb", "Files over USB ended");
    s_state = RLP_USBF_OFF;
    s_running = false;
    vTaskDelete(NULL);
}

void rlp_usbf_start(bool asks) {
    if (s_running) return;
    ses_t *s = NULL;
    const char *bad = NULL;
    bool open = false;
    if (shut()) bad = "The board is locked or still starting";
    else if (!(s = calloc(1, sizeof(*s)))) bad = "Not enough memory. Try again";
    if (s && !(open = line_open())) bad = "Not enough memory. Try again";
    if (s) {
        s->rx.buf = s->in;
        s->last = -1;
        s->speed = SLOW;
        s_stop = false;
        s_state = asks ? RLP_USBF_ASKING : RLP_USBF_ON;
        s_running = true;
    }
    printf(bad ? "\n@no %s\n" : "\n@ok files\n", bad ? bad : "");
    fflush(stdout);
    if (!bad && xTaskCreate(task, "usbfiles", 5120, s, 5, NULL) == pdPASS) {
        rlp_log_event(RLP_LOG_INFO, "usb", "Files over USB");
        return;
    }
    if (open) line_close();
    free(s);
    s_state = RLP_USBF_OFF;
    s_running = false;
}

void rlp_usbf_poll(void) {
    if (s_running) return;
    static uint8_t s_at;
    uint8_t c = 0;
    for (int i = 0; i < 128; ++i) {
        if (uart_ll_get_rxfifo_len(UART_LL_GET_HW(PORT)) > 0U) uart_ll_read_rxfifo(UART_LL_GET_HW(PORT), &c, 1);
#if CONFIG_IDF_TARGET_ESP32S3
        else if (usb_serial_jtag_ll_rxfifo_data_available()) usb_serial_jtag_ll_read_rxfifo(&c, 1);
#endif
        else return;
        if (rlp_usbf_hail(&s_at, c)) {
            rlp_usbf_start(true);
            return;
        }
    }
}
