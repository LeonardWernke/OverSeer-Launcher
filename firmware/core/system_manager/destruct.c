#include "system_manager/destruct.h"

#include <string.h>
#include <time.h>
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "logging_manager/logging_manager.h"
#include "mbedtls/pkcs5.h"
#include "nvs.h"
#include "update_manager/update_manager.h"
#include "vault/vault.h"

#define NVS_NS        "seer_dead"
#define KEY_STATE     "state"
#define STATE_VERSION 1U
#define KDF_ROUNDS    4096U
#define MAX_BAD       5U
#define LOCK_S        60U
#define LOCK_MAX_S    3600U
#define SAVE_MIN      15U   /* Flash wear: the time switched on is saved this often */
#define SHORT_GRACE_S 120U  /* After a restart during the countdown */

typedef struct {
    uint8_t  version;
    uint8_t  code_set;
    uint8_t  remote;
    uint8_t  decoy;
    uint8_t  days;
    uint8_t  bad;       /* Wrong codes in a row. Kept over restarts */
    uint8_t  late;      /* The countdown has run before */
    uint8_t  card;      /* Always 0 before this setting existed */
    uint8_t  salt[16];
    uint8_t  hash[32];
    int64_t  last_in;
    uint32_t on_min;
    uint8_t  locked;    /* These four were unused and 0 before */
    uint8_t  lock_start;
    uint8_t  dead_lock;
    uint8_t  disable;
} state_t;

/* Values of lock_start and locked. Older versions know only 0 and 1 and take the rest as 1. */
#define ON_START   1U
#define ON_SLEEP   2U
#define ALL_LOCKED 1U
#define SCREEN_LOCKED 2U

static state_t           s_st;
static SemaphoreHandle_t s_lock;
static int64_t           s_owner_until;
static int64_t           s_locked_until; /* These four: microseconds since start, 0: not set */
static int64_t           s_grace_end;
static int64_t           s_fire_at;
static int64_t           s_min_mark;
static int64_t           s_next_poll;

static void take(void) { xSemaphoreTake(s_lock, portMAX_DELAY); }
static void give(void) { xSemaphoreGive(s_lock); }

static esp_err_t save(void) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, KEY_STATE, &s_st, sizeof(s_st));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static bool derive(const char *code, const uint8_t salt[16], uint8_t out[32]) {
    return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const unsigned char *)code, strlen(code),
                                         salt, 16, KDF_ROUNDS, 32, out) == 0;
}

static void lock_after(uint8_t bad) {
    uint32_t s = LOCK_S;
    for (uint8_t i = MAX_BAD; i < bad && s < LOCK_MAX_S; ++i) s *= 2U;
    s_locked_until = esp_timer_get_time() + (int64_t)(s < LOCK_MAX_S ? s : LOCK_MAX_S) * 1000000;
}

/* Called with the lock taken. */
static esp_err_t check(const char *code) {
    if (!s_st.code_set) return ESP_ERR_NOT_FOUND;
    if (s_locked_until > esp_timer_get_time()) return ESP_ERR_INVALID_STATE;
    if (!rlp_dead_code_ok(code)) return ESP_ERR_INVALID_ARG;

    /* The try is counted and saved before the check: cutting the power does not give more tries. */
    if (s_st.bad < UINT8_MAX) s_st.bad++;
    if (save() != ESP_OK) return ESP_FAIL;
    uint8_t h[32];
    if (!derive(code, s_st.salt, h)) return ESP_FAIL;
    uint8_t diff = 0;
    for (size_t i = 0; i < sizeof(h); ++i) diff |= (uint8_t)(h[i] ^ s_st.hash[i]);
    if (diff != 0) {
        rlp_log_event(RLP_LOG_WARN, "dead", "Wrong self-destruct code (%u in a row)", (unsigned)s_st.bad);
        if (s_st.bad >= MAX_BAD) lock_after(s_st.bad);
        return ESP_ERR_INVALID_CRC;
    }
    s_st.bad = 0;
    s_locked_until = 0;
    return ESP_OK;
}

static void owner_here(void) { s_owner_until = esp_timer_get_time() + (int64_t)RLP_DESTRUCT_OWNER_S * 1000000; }

/* Called with the lock taken. For the screen: NULL is enough shortly after the right code. */
static esp_err_t check_owner(const char *code) {
    if (!code && !s_st.code_set) return ESP_ERR_NOT_FOUND;
    const esp_err_t err = code ? check(code) : s_owner_until > esp_timer_get_time() ? ESP_OK : ESP_ERR_NOT_ALLOWED;
    if (err == ESP_OK) owner_here();
    return err;
}

static void restart_time(void) { /* Also ends the countdown */
    const int64_t now = (int64_t)time(NULL);
    s_st.last_in = now >= RLP_DEAD_CLOCK_MIN ? now : 0;
    s_st.on_min = 0;
    s_st.late = 0;
    s_grace_end = 0;
    s_min_mark = esp_timer_get_time();
}

static rlp_dead_t dead(void) {
    return (rlp_dead_t){ .days = s_st.days, .last_in = s_st.last_in, .on_min = s_st.on_min };
}

void rlp_destruct_init(void) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_st);
        if (nvs_get_blob(h, KEY_STATE, &s_st, &len) != ESP_OK || len != sizeof(s_st) ||
            s_st.version != STATE_VERSION || s_st.days > RLP_DEAD_DAYS_MAX) {
            memset(&s_st, 0, sizeof(s_st));
        }
        nvs_close(h);
    }
    if (s_st.bad >= MAX_BAD) lock_after(s_st.bad);
    if (s_st.code_set && (s_st.lock_start & ON_START)) s_st.locked = ALL_LOCKED;
    s_min_mark = esp_timer_get_time();
    /* A wipe that lost power goes on, whatever is left of the settings. */
    if (rlp_update_get_wipe_mark() != RLP_WIPE_MARK_NONE) {
        const rlp_wipe_mark_t m = rlp_update_get_wipe_mark();
        s_st.decoy = RLP_WIPE_MARK_HAS(m, RLP_WIPE_DECOY);
        s_st.card = RLP_WIPE_MARK_HAS(m, RLP_WIPE_CARD);
        s_st.disable = RLP_WIPE_MARK_HAS(m, RLP_WIPE_DISABLE);
        s_fire_at = 1;
    }
}

void rlp_destruct_get(rlp_destruct_status_t *out) {
    memset(out, 0, sizeof(*out));
    if (!s_lock) return;
    take();
    const int64_t t = esp_timer_get_time();
    const int64_t now = (int64_t)time(NULL);
    out->code_set = s_st.code_set != 0;
    out->remote = s_st.remote != 0;
    out->decoy = s_st.decoy != 0;
    out->card = s_st.card != 0;
    out->disable = s_st.disable != 0;
    out->dead_lock = s_st.dead_lock != 0;
    out->lock_start = (s_st.lock_start & ON_START) != 0;
    out->lock_sleep = (s_st.lock_start & ON_SLEEP) != 0;
    out->owner = s_owner_until > t;
    out->locked = s_st.locked != 0;
    out->days = s_st.days;
    out->clock_set = now >= RLP_DEAD_CLOCK_MIN;
    if (s_st.days > 0) {
        const rlp_dead_t d = dead();
        out->left_min = rlp_dead_left_min(&d, now);
        out->warn = rlp_dead_warn(&d, out->left_min);
    }
    if (s_grace_end > 0) {
        out->grace = true;
        out->grace_s = s_grace_end > t ? (uint32_t)((s_grace_end - t + 999999) / 1000000) : 0U;
    }
    if (s_locked_until > t) out->locked_s = (uint32_t)((s_locked_until - t + 999999) / 1000000);
    give();
}

void rlp_destruct_make_fresh(void *data, size_t len) {
    state_t s;
    if (len != sizeof(s)) return;
    memcpy(&s, data, sizeof(s));
    s.last_in = 0;
    s.on_min = 0;
    s.late = s.bad = s.locked = 0;
    memcpy(data, &s, sizeof(s));
}

esp_err_t rlp_destruct_set_code(const char *code) {
    if (!rlp_dead_code_ok(code)) return ESP_ERR_INVALID_ARG;
    take();
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (!s_st.code_set) {
        memset(&s_st, 0, sizeof(s_st));
        s_st.version = STATE_VERSION;
        esp_fill_random(s_st.salt, sizeof(s_st.salt));
        err = derive(code, s_st.salt, s_st.hash) ? ESP_OK : ESP_FAIL;
        s_st.code_set = err == ESP_OK;
        restart_time();
        if (err == ESP_OK) err = save();
        if (err != ESP_OK) memset(&s_st, 0, sizeof(s_st));
        else owner_here();
    }
    give();
    if (err == ESP_OK) rlp_log_event(RLP_LOG_INFO, "dead", "Self-destruct code set");
    return err;
}

esp_err_t rlp_destruct_clear(const char *code) {
    take();
    esp_err_t err = check(code);
    if (err == ESP_OK) {
        memset(&s_st, 0, sizeof(s_st));
        s_owner_until = 0;
        restart_time();
        err = save();
    }
    give();
    if (err == ESP_OK) rlp_log_event(RLP_LOG_INFO, "dead", "Self-destruct is off");
    return err;
}

esp_err_t rlp_destruct_config(const char *code, const rlp_destruct_cfg_t *cfg) {
    if (cfg->days > RLP_DEAD_DAYS_MAX) return ESP_ERR_INVALID_ARG;
    take();
    esp_err_t err = check_owner(code);
    if (err == ESP_OK) {
        s_st.remote = cfg->remote;
        s_st.decoy = cfg->decoy;
        s_st.card = cfg->card;
        s_st.disable = cfg->disable;
        s_st.dead_lock = cfg->dead_lock;
        s_st.lock_start = (uint8_t)((cfg->lock_start ? ON_START : 0U) | (cfg->lock_sleep ? ON_SLEEP : 0U));
        s_st.days = cfg->days;
        restart_time();
        err = save();
    }
    give();
    if (err == ESP_OK) {
        rlp_log_event(RLP_LOG_INFO, "dead", "Self-destruct: web %s, switch %u days", cfg->remote ? "on" : "off",
                      (unsigned)cfg->days);
    }
    return err;
}

static esp_err_t check_in(esp_err_t err) { /* Called with the lock taken, which it gives back */
    if (err == ESP_OK) {
        restart_time();
        err = save();
    }
    give();
    if (err == ESP_OK) rlp_log_event(RLP_LOG_INFO, "dead", "Checked in");
    return err;
}

esp_err_t rlp_destruct_check_in(const char *code) {
    take();
    return check_in(check_owner(code));
}

esp_err_t rlp_destruct_check_in_web(const char *code) {
    take();
    return check_in(check(code));
}

esp_err_t rlp_destruct_check_in_known(void) {
    take();
    return check_in(!s_st.code_set ? ESP_ERR_NOT_FOUND : s_st.locked == ALL_LOCKED ? ESP_ERR_NOT_ALLOWED : ESP_OK);
}

esp_err_t rlp_destruct_fire(const char *code, bool from_web) {
    take();
    esp_err_t err = from_web && !s_st.remote ? ESP_ERR_NOT_ALLOWED : check(code);
    if (err == ESP_OK) s_fire_at = esp_timer_get_time() + 1000000; /* The web page still gets its answer */
    give();
    return err;
}

esp_err_t rlp_destruct_lock(void) {
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    take();
    esp_err_t err = s_st.code_set ? ESP_OK : ESP_ERR_NOT_FOUND;
    if (err == ESP_OK) {
        s_owner_until = 0;
        s_st.locked = ALL_LOCKED; /* Also when it cannot be saved: then only until the next start */
        err = save();
    }
    give();
    if (err != ESP_ERR_NOT_FOUND) rlp_log_event(RLP_LOG_WARN, "dead", "Board locked");
    return err;
}

esp_err_t rlp_destruct_unlock(const char *code, bool at_screen) {
    take();
    esp_err_t err = check(code);
    if (err == ESP_OK) {
        if (at_screen) owner_here();
        const uint8_t was = s_st.locked;
        s_st.locked = 0;
        restart_time();
        err = save();
        if (err != ESP_OK) s_st.locked = was;
    }
    give();
    if (err == ESP_OK) rlp_log_event(RLP_LOG_INFO, "dead", "Board unlocked");
    return err;
}

bool rlp_destruct_is_locked(void) { return s_st.locked == ALL_LOCKED; }

void rlp_destruct_screen_off(void) {
    if (!s_lock) return;
    take();
    s_owner_until = 0;
    const bool lock = s_st.code_set && (s_st.lock_start & ON_SLEEP) && !s_st.locked && s_grace_end == 0;
    if (lock) {
        s_st.locked = SCREEN_LOCKED;
        save();
    }
    give();
    if (lock) rlp_log_event(RLP_LOG_INFO, "dead", "Screen locked");
}

bool rlp_destruct_poll(void) {
    const int64_t t = esp_timer_get_time();
    if (!s_lock || t < s_next_poll) return false;
    s_next_poll = t + 250000;
    take();
    const int64_t now = (int64_t)time(NULL);
    /* A switch that only locks has nothing left to do on a locked board. */
    if (s_st.code_set && s_st.days > 0 && !(s_st.dead_lock && s_st.locked == ALL_LOCKED)) {
        rlp_dead_t d = dead();
        bool changed = rlp_dead_set_clock(&d, now);
        s_st.last_in = d.last_in;
        while (t - s_min_mark >= 60000000) {
            s_min_mark += 60000000;
            s_st.on_min++;
            if (s_st.on_min % SAVE_MIN == 0U) changed = true;
        }
        d.on_min = s_st.on_min;
        const bool over = rlp_dead_left_min(&d, now) == 0U;
        if (s_grace_end > 0 && !over && s_fire_at == 0) {
            /* The clock was wrong and has been corrected */
            s_grace_end = 0;
            s_st.late = 0;
            changed = true;
            rlp_log_event(RLP_LOG_WARN, "dead", "Clock corrected: countdown stopped");
        }
        if (s_grace_end == 0 && over) {
            s_grace_end = t + (int64_t)(s_st.late ? SHORT_GRACE_S : RLP_DESTRUCT_GRACE_S) * 1000000;
            s_st.late = 1;
            changed = true;
            rlp_log_event(RLP_LOG_WARN, "dead", "No check-in: countdown started");
        }
        if (changed) save();
        if (s_grace_end > 0 && t >= s_grace_end && s_fire_at == 0) {
            /* With the vault locked there is no Wi-Fi and so no clock. Then only the time switched on has
             * run out, which is no reason to erase the board. */
            if (s_st.dead_lock || (rlp_vault_locked() && now < RLP_DEAD_CLOCK_MIN)) {
                s_owner_until = 0;
                s_st.locked = ALL_LOCKED;
                restart_time();
                save();
                rlp_log_event(RLP_LOG_WARN, "dead", "No check-in: board locked");
            } else {
                s_fire_at = t;
            }
        }
    }
    const bool fire = s_fire_at > 0 && t >= s_fire_at;
    give();
    return fire;
}
