/* The whole life of the dead man's switch on the PC, with a clock the test can turn. Nothing is erased:
 * rlp_destruct_poll() only says when the UI task would do it. */
#include <stdio.h>
#include <string.h>
#include <time.h>

static time_t s_clock; /* Seconds, 0: not set */
#define time(x) s_clock
#include "../firmware/core/system_manager/destruct.c"
#undef time

static int64_t         s_now;
static uint8_t         s_flash[256];
static size_t          s_flash_len;
static bool            s_flash_bad;
static rlp_wipe_mark_t s_mark;
static int             s_bad;

int64_t esp_timer_get_time(void) { return s_now; }
void esp_fill_random(void *b, size_t n) { memset(b, 0x5A, n); }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { static int m; return &m; }
void xSemaphoreTake(SemaphoreHandle_t s, int w) { (void)w; if ((*s)++) { printf("DEADLOCK\n"); s_bad++; } }
void xSemaphoreGive(SemaphoreHandle_t s) { (*s)--; }
void rlp_log_event(int l, const char *t, const char *f, ...) { (void)l; (void)t; (void)f; }
static bool s_vault_locked;
bool rlp_vault_locked(void) { return s_vault_locked; }
rlp_wipe_mark_t rlp_update_get_wipe_mark(void) { return s_mark; }
int mbedtls_pkcs5_pbkdf2_hmac_ext(int md, const unsigned char *pw, size_t n, const unsigned char *salt, size_t sl,
                                  unsigned int r, unsigned int kl, unsigned char *out) {
    (void)md; (void)sl; (void)r;
    memset(out, 0, kl);
    for (size_t i = 0; i < n; ++i) out[i] = (unsigned char)(pw[i] ^ salt[i]);
    return 0;
}
esp_err_t nvs_open(const char *ns, int m, nvs_handle_t *h) { (void)ns; (void)m; *h = 1; return ESP_OK; }
esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *o, size_t *n) {
    (void)h; (void)k;
    if (!s_flash_len) return ESP_ERR_NOT_FOUND;
    memcpy(o, s_flash, s_flash_len);
    *n = s_flash_len;
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *i, size_t n) {
    (void)h; (void)k;
    if (s_flash_bad) return ESP_FAIL;
    memcpy(s_flash, i, n);
    s_flash_len = n;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }

#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); s_bad++; } } while (0)

/* Restart: RAM is lost, flash stays. The clock starts unset. */
static void restart(void) {
    memset(&s_st, 0, sizeof(s_st));
    s_now = s_owner_until = s_locked_until = s_grace_end = s_fire_at = s_min_mark = s_next_poll = 0;
    s_clock = 0;
    rlp_destruct_init();
}

/* Lets time pass in steps of 10 s. True: it would erase now. */
static bool run(int64_t seconds) {
    for (int64_t i = 0; i < seconds; i += 10) {
        s_now += 10000000;
        if (s_clock) s_clock += 10;
        if (rlp_destruct_poll()) return true;
    }
    return false;
}

static rlp_destruct_status_t st(void) { rlp_destruct_status_t s; rlp_destruct_get(&s); return s; }

static rlp_destruct_cfg_t s_extra; /* The choices that most tests leave off */
static esp_err_t cfg(const char *code, bool remote, bool card, uint8_t days) {
    rlp_destruct_cfg_t c = s_extra;
    c.remote = remote;
    c.decoy = true;
    c.card = card;
    c.days = days;
    return rlp_destruct_config(code, &c);
}

static void fresh(uint8_t days, bool remote) {
    s_flash_len = 0;
    s_mark = RLP_WIPE_MARK_NONE;
    restart();
    s_clock = 1800000000;
    CHECK(rlp_destruct_set_code("246802") == ESP_OK);
    CHECK(cfg("246802", remote, false, days) == ESP_OK);
}

int main(void) {
    const int64_t H = 3600, D = 86400;

    /* Off: nothing ever happens */
    restart();
    s_clock = 1800000000;
    CHECK(!run(40 * D));
    CHECK(rlp_destruct_fire("246802", false) == ESP_ERR_NOT_FOUND);
    fresh(0, true);
    CHECK(!run(40 * D));

    /* Reminder, countdown, erase */
    fresh(3, false);
    CHECK(!run(2 * D - H) && !st().warn);
    CHECK(!run(2 * H) && st().warn && !st().grace);
    CHECK(!run(23 * H) && st().grace && st().grace_s <= 900U);
    CHECK(run(16 * 60));

    /* A locked vault and no clock: the time switched on runs out, but the board only locks */
    fresh(1, false);
    restart();
    s_vault_locked = true;
    CHECK(!run(3 * D) && st().locked && rlp_destruct_is_locked());
    CHECK(rlp_destruct_unlock("246802", true) == ESP_OK && !st().locked);
    /* With the clock set it erases as before, and so it does without a vault */
    fresh(1, false);
    CHECK(run(2 * D));
    s_vault_locked = false;
    fresh(1, false);
    restart();
    CHECK(run(2 * D));
    /* The right passphrase is a check-in, but it does not open a locked board */
    fresh(3, false);
    CHECK(!run(2 * D + 12 * H) && st().warn);
    CHECK(rlp_destruct_check_in_known() == ESP_OK && !st().warn && !run(2 * D - H));
    CHECK(rlp_destruct_lock() == ESP_OK && rlp_destruct_check_in_known() == ESP_ERR_NOT_ALLOWED);

    /* The code stops the countdown and starts the time again */
    fresh(1, false);
    CHECK(!run(D + 60) && st().grace);
    CHECK(rlp_destruct_check_in("246801") == ESP_ERR_INVALID_CRC && st().grace);
    CHECK(rlp_destruct_check_in("246802") == ESP_OK && !st().grace);
    CHECK(!run(D - 120));

    /* Restarts do not gain time: a long absence, then a shorter countdown */
    fresh(1, false);
    CHECK(!run(D + 60) && st().grace);
    restart();
    s_clock = 1800000000 + 2 * D;
    CHECK(!run(20) && st().grace && st().grace_s <= 120U);
    CHECK(run(130));

    /* Without a clock only the time switched on counts */
    fresh(1, false);
    restart();
    CHECK(!run(12 * H) && !st().grace && !st().clock_set);
    restart();
    CHECK(!run(11 * H) && !st().grace);
    CHECK(run(2 * H));

    /* A clock that jumps ahead and is corrected must not erase */
    fresh(3, false);
    CHECK(!run(H));
    s_clock += 400 * D;
    CHECK(!run(60) && st().grace);
    s_clock -= 400 * D;
    CHECK(!run(20) && !st().grace);
    CHECK(!run(D));

    /* The web page needs its permission */
    fresh(0, false);
    CHECK(rlp_destruct_fire("246802", true) == ESP_ERR_NOT_ALLOWED && !run(60));
    fresh(0, true);
    CHECK(rlp_destruct_fire("246801", true) == ESP_ERR_INVALID_CRC && !run(60));
    CHECK(rlp_destruct_fire("246802", true) == ESP_OK && run(20) && st().decoy);

    /* Lock: kept over a restart, longer each time, and no free tries when the flash is broken */
    fresh(0, true);
    for (int i = 0; i < 5; ++i) CHECK(rlp_destruct_fire("246801", true) == ESP_ERR_INVALID_CRC);
    CHECK(rlp_destruct_fire("246802", true) == ESP_ERR_INVALID_STATE && st().locked_s == 60U);
    restart();
    CHECK(rlp_destruct_fire("246802", true) == ESP_ERR_INVALID_STATE);
    run(70);
    CHECK(rlp_destruct_fire("246801", true) == ESP_ERR_INVALID_CRC && st().locked_s == 120U);
    run(130);
    s_flash_bad = true;
    CHECK(rlp_destruct_fire("246802", true) == ESP_FAIL && !run(20));
    s_flash_bad = false;
    CHECK(rlp_destruct_check_in("246802") == ESP_OK);

    /* An erase that lost power goes on, also when the settings are gone already */
    s_flash_len = 0;
    for (unsigned c = 0; c < 8U; ++c) {
        s_mark = RLP_WIPE_MARK(c);
        restart();
        CHECK(run(10) && st().decoy == ((c & RLP_WIPE_DECOY) != 0U) && st().card == ((c & RLP_WIPE_CARD) != 0U) &&
              st().disable == ((c & RLP_WIPE_DISABLE) != 0U));
    }

    /* The whole card only when chosen, and the choice survives a restart */
    fresh(0, true);
    CHECK(!st().card);
    CHECK(cfg("246801", true, true, 0) == ESP_ERR_INVALID_CRC && !st().card);
    CHECK(cfg("246802", true, true, 0) == ESP_OK && st().card);
    restart();
    CHECK(st().card);
    CHECK(rlp_destruct_clear("246802") == ESP_OK && !st().card);

    /* Lock: needs a code to exist, stays over restarts, and only the code opens it */
    s_flash_len = 0;
    s_mark = RLP_WIPE_MARK_NONE;
    restart();
    CHECK(rlp_destruct_lock() == ESP_ERR_NOT_FOUND && !rlp_destruct_is_locked());
    fresh(0, false);
    CHECK(!st().locked && rlp_destruct_lock() == ESP_OK && st().locked);
    restart();
    CHECK(rlp_destruct_is_locked() && rlp_destruct_check_in("246802") == ESP_OK && st().locked);
    CHECK(rlp_destruct_unlock("246801", false) == ESP_ERR_INVALID_CRC && st().locked);
    s_flash_bad = true;
    CHECK(rlp_destruct_unlock("246802", false) == ESP_FAIL && st().locked);
    s_flash_bad = false;
    CHECK(rlp_destruct_unlock("246802", false) == ESP_OK && !st().locked);
    restart();
    CHECK(!st().locked);

    /* Locked at every start when chosen */
    s_extra.lock_start = true;
    fresh(0, false);
    CHECK(!st().locked);
    restart();
    CHECK(st().locked && rlp_destruct_unlock("246802", false) == ESP_OK);
    restart();
    CHECK(st().locked);
    s_extra.lock_start = false;

    /* A locked board still erases when the time is up */
    fresh(1, false);
    CHECK(rlp_destruct_lock() == ESP_OK && !run(D + 60) && st().grace && st().locked);
    CHECK(run(16 * 60));

    /* The switch that only locks never erases, however long it takes */
    s_extra.dead_lock = true;
    fresh(1, false);
    CHECK(!run(D + 60) && st().grace && !st().locked);
    CHECK(!run(16 * 60) && st().locked && !st().grace);
    restart();
    s_clock = 1800000000 + 30 * D;
    CHECK(!run(40 * D) && st().locked && !st().grace);
    CHECK(rlp_destruct_unlock("246802", false) == ESP_OK && !run(D - H) && !st().grace);
    s_extra.dead_lock = false;

    /* Settings of an older version: the new choices are off */
    fresh(3, true);
    CHECK(sizeof(state_t) == 72U && !st().disable && !st().dead_lock && !st().lock_start && !st().locked);

    /* The code counts for five minutes at the screen, longer with each use */
    s_extra = (rlp_destruct_cfg_t){0};
    fresh(0, false);
    CHECK(st().owner && cfg(NULL, true, false, 0) == ESP_OK && st().remote);
    CHECK(!run(290) && st().owner && cfg(NULL, false, false, 0) == ESP_OK && !run(290) && st().owner);
    CHECK(rlp_destruct_check_in(NULL) == ESP_OK);
    CHECK(!run(310) && !st().owner);
    CHECK(cfg(NULL, true, false, 0) == ESP_ERR_NOT_ALLOWED && rlp_destruct_check_in(NULL) == ESP_ERR_NOT_ALLOWED);
    CHECK(!st().remote && s_st.bad == 0);
    /* It never erases, removes the code or unlocks */
    CHECK(rlp_destruct_check_in("246802") == ESP_OK && st().owner);
    CHECK(rlp_destruct_fire(NULL, false) != ESP_OK && rlp_destruct_clear(NULL) != ESP_OK && !run(20) && st().code_set);
    CHECK(rlp_destruct_lock() == ESP_OK && !st().owner && rlp_destruct_unlock(NULL, true) != ESP_OK && st().locked);
    CHECK(cfg(NULL, true, false, 0) == ESP_ERR_NOT_ALLOWED && rlp_destruct_check_in_known() == ESP_ERR_NOT_ALLOWED);
    CHECK(rlp_destruct_unlock("246802", false) == ESP_OK && !st().owner);
    CHECK(rlp_destruct_check_in_web("246802") == ESP_OK && !st().owner && rlp_destruct_check_in_known() == ESP_OK);
    CHECK(rlp_destruct_lock() == ESP_OK && rlp_destruct_unlock("246802", true) == ESP_OK && st().owner);
    CHECK(rlp_destruct_check_in("246801") == ESP_ERR_INVALID_CRC);
    restart();
    CHECK(!st().owner);
    CHECK(rlp_destruct_check_in("246802") == ESP_OK && rlp_destruct_clear("246802") == ESP_OK && !st().owner);
    CHECK(rlp_destruct_check_in(NULL) == ESP_ERR_NOT_FOUND && rlp_destruct_check_in_known() == ESP_ERR_NOT_FOUND);

    /* A dark display: ends the five minutes, and locks only the screen, if wanted */
    fresh(0, false);
    rlp_destruct_screen_off();
    CHECK(!st().owner && !st().locked);
    s_extra.lock_sleep = true;
    fresh(0, false);
    CHECK(st().lock_sleep && !st().lock_start && !st().locked);
    rlp_destruct_screen_off();
    CHECK(st().locked && !rlp_destruct_is_locked());
    restart();
    CHECK(st().locked && !rlp_destruct_is_locked()); /* RESET does not go around it */
    CHECK(rlp_destruct_check_in_known() == ESP_OK && st().locked);
    CHECK(rlp_destruct_unlock("246801", true) == ESP_ERR_INVALID_CRC && st().locked);
    s_flash_bad = true;
    CHECK(rlp_destruct_unlock("246802", true) != ESP_OK && st().locked && !rlp_destruct_is_locked());
    s_flash_bad = false;
    CHECK(rlp_destruct_lock() == ESP_OK && rlp_destruct_is_locked()); /* From screen to the whole board */
    rlp_destruct_screen_off();
    CHECK(rlp_destruct_is_locked());
    CHECK(rlp_destruct_unlock("246802", true) == ESP_OK && !st().locked && st().lock_sleep);
    /* With the start lock, too, a restart closes everything */
    s_extra.lock_start = true;
    fresh(0, false);
    CHECK(st().lock_sleep && st().lock_start);
    rlp_destruct_screen_off();
    restart();
    CHECK(rlp_destruct_is_locked());
    /* The dead man's switch goes on behind a locked screen */
    s_extra = (rlp_destruct_cfg_t){ .lock_sleep = true, .dead_lock = true };
    fresh(1, false);
    rlp_destruct_screen_off();
    CHECK(!run(86400 + 1000) && rlp_destruct_is_locked());
    s_extra.dead_lock = false;
    fresh(1, false);
    rlp_destruct_screen_off();
    CHECK(run(86400 + 1000));
    /* Without a code there is no lock */
    s_flash_len = 0;
    restart();
    rlp_destruct_screen_off();
    CHECK(!st().locked);
    s_extra = (rlp_destruct_cfg_t){0};

    printf(s_bad ? "%d problems\n" : "PASS self-destruct life cycle\n", s_bad);
    return s_bad != 0;
}
