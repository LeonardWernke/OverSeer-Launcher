/* The part of the vault that works with the board: start, jobs, and what happens before an app starts.
 * The chip and the other managers are played by the functions below. */
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static size_t copy_text(char *d, const char *s, size_t n) {
    const size_t l = strlen(s);
    if (n) { const size_t k = l < n ? l : n - 1U; memcpy(d, s, k); d[k] = '\0'; }
    return l;
}
#undef strlcpy
#define strlcpy copy_text
#include "../firmware/core/vault/vault_board.c"

static int s_failed;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s   [%s]\n", __LINE__, #x, s_did); s_failed++; } } while (0)

/* What was called, in order */
static char s_did[2048];
static void did(const char *w) { strcat(strcat(s_did, w), " "); }
static bool before(const char *a, const char *b) {
    const char *x = strstr(s_did, a), *y = strstr(s_did, b);
    return x && y && x < y;
}
#define DID(w) (strstr(s_did, w) != NULL)

/* ---- the chip ---- */
static uint8_t   s_space[RLP_SPACE_SIZE], s_nvs[0x4000], s_files[0x10000];
static const esp_partition_t k_nvs = { 0x9000, sizeof(s_nvs), "nvs" }, k_files = { 0x160000, sizeof(s_files), "seerfs" },
                             k_slot = { 0x170000, RLP_SPACE_SIZE, "ota_1" };
static uint8_t  *mem(const esp_partition_t *p) { return p == &k_nvs ? s_nvs : p == &k_files ? s_files : s_space; }
static shutdown_handler_t s_hook;
static jmp_buf   s_off;
static TaskFunction_t s_task;
static void     *s_task_arg;
static bool      s_no_task, s_no_part, s_read_fails;
static size_t    s_zeroed;
static int       s_heap_blocks, s_random_on;

void bootloader_random_enable(void) { s_random_on++; }
void bootloader_random_disable(void) { s_random_on--; }
void esp_fill_random(void *b, size_t n) { CHECK(s_random_on == 1); memset(b, 0x5A, n); }
void mbedtls_platform_zeroize(void *p, size_t n) { if (p) memset(p, 0, n); s_zeroed += n; }
size_t heap_caps_get_largest_free_block(unsigned c) { (void)c; return s_heap_blocks > 0 ? 1000U * (size_t)s_heap_blocks : 0U; }
void *heap_caps_malloc(size_t n, unsigned c) { (void)c; s_heap_blocks--; return malloc(n); }
esp_err_t esp_register_shutdown_handler(shutdown_handler_t h) { s_hook = h; return ESP_OK; }
void esp_restart(void) { if (s_hook) s_hook(); did("restart"); longjmp(s_off, 1); }
int xTaskCreate(TaskFunction_t f, const char *n, uint32_t s, void *a, int p, void *o) {
    (void)n; (void)s; (void)p; (void)o;
    if (s_no_task) return 0;
    s_task = f;
    s_task_arg = a;
    return pdPASS;
}
void vTaskDelete(void *t) { (void)t; }
static int s_busy_for;
void vTaskDelay(uint32_t t) { (void)t; if (s_busy_for > 0) s_busy_for--; }
const esp_partition_t *esp_partition_find_first(esp_partition_type_t t, esp_partition_subtype_t s, const char *l) {
    (void)t; (void)l;
    return s_no_part ? NULL : s == ESP_PARTITION_SUBTYPE_DATA_NVS ? &k_nvs : &k_files;
}
esp_err_t esp_partition_read(const esp_partition_t *p, size_t at, void *o, size_t n) {
    if (s_read_fails) return ESP_FAIL;
    memcpy(o, mem(p) + at, n);
    return ESP_OK;
}
esp_err_t esp_partition_read_raw(const esp_partition_t *p, size_t at, void *o, size_t n) { return esp_partition_read(p, at, o, n); }
esp_err_t esp_partition_write_raw(const esp_partition_t *p, size_t at, const void *d, size_t n) { memcpy(mem(p) + at, d, n); return ESP_OK; }
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t at, size_t n) { memset(mem(p) + at, 0xFF, n); return ESP_OK; }
esp_err_t esp_flash_read(void *c, void *o, uint32_t at, uint32_t n) { (void)c; memcpy(o, s_space + (at - RLP_SPACE_OFFSET), n); return ESP_OK; }
esp_err_t esp_flash_erase_region(void *c, uint32_t at, uint32_t n) { (void)c; memset(s_space + (at - RLP_SPACE_OFFSET), 0xFF, n); return ESP_OK; }
static esp_err_t s_init_err;
esp_err_t nvs_flash_init(void) { did("nvs_open"); return s_init_err; }
esp_err_t nvs_flash_deinit(void) { did("nvs_close"); return ESP_OK; }

/* ---- the rest of the launcher ---- */
static bool s_von, s_vlocked, s_want_scrub, s_claimed, s_claim_ok = true;
static esp_err_t s_job_err;
static char s_pass_a[128], s_pass_b[128];
void rlp_log_event(rlp_log_level_t l, const char *t, const char *f, ...) { (void)l; (void)t; (void)f; }
bool rlp_vault_on(void) { return s_von; }
bool rlp_vault_locked(void) { return s_vlocked; }
esp_err_t rlp_vault_rng_seed(const uint8_t *s, size_t n) { CHECK(n == RLP_VAULT_SEED_LEN && s[0] == 0x5A && s_random_on == 0); did("seed"); return ESP_OK; }
esp_err_t rlp_vault_load(bool *scrub) { *scrub = s_want_scrub; return ESP_OK; }
esp_err_t rlp_vault_scrub_done(void) { did("scrub_done"); return ESP_OK; }
void rlp_vault_forget(void) { did("forget_key"); }
void rlp_cfg_forget_secrets(void) { did("forget_nets"); }
void rlp_net_forget_secrets(void) { did("forget_ap"); }
void rlp_web_forget_secrets(void) { did("forget_pin"); }
void rlp_web_tls_forget_secrets(void) { did("forget_tls"); }
esp_err_t rlp_vault_random(void *o, size_t n) { memset(o, 0, n); return ESP_OK; }
bool rlp_vault_pass_ok(const char *p) { (void)p; return true; }
uint32_t rlp_vault_measure_rounds(void) { return 30000U; }
static esp_err_t job(const char *n, const char *a, const char *b) {
    did(n);
    strcpy(s_pass_a, a);
    strcpy(s_pass_b, b ? b : "");
    CHECK(rlp_vault_job_busy());
    if (strcmp(n, "unlock") != 0) CHECK(!rlp_vault_net_ok() && s_claimed);
    return s_job_err;
}
esp_err_t rlp_vault_unlock(const char *p) { return job("unlock", p, NULL); }
esp_err_t rlp_vault_turn_on(const char *p, uint32_t r) { CHECK(r == 30000U); return job("turn_on", p, NULL); }
esp_err_t rlp_vault_change(const char *o, const char *n, uint32_t r) { CHECK(r == 30000U); return job("change", o, n); }
esp_err_t rlp_vault_turn_off(const char *p) { return job("turn_off", p, NULL); }
esp_err_t rlp_cfg_save_scrubbed(void) { did("save_nets"); return ESP_OK; }
void rlp_web_stop(void) { did("web_stop"); }
void rlp_net_shutdown(void) { did("net_off"); }
void rlp_gh_get_status(rlp_gh_status_t *g) { memset(g, 0, sizeof(*g)); g->busy = s_busy_for > 0; }
bool rlp_update_claim_op(rlp_flash_op_t o) { (void)o; if (!s_claim_ok) return false; s_claimed = true; return true; }
void rlp_update_release_op(rlp_flash_op_t o) { (void)o; s_claimed = false; did("release"); }
static rlp_ota_status_t s_ota;
const rlp_ota_status_t *rlp_update_get_status(void) { return &s_ota; }
bool rlp_space_supported(void) { return true; }
static rlp_space_plan_t s_plan;
void rlp_space_current(rlp_space_plan_t *p) { *p = s_plan; }
bool rlp_space_part(const rlp_space_plan_t *p, uint8_t i, rlp_space_data_t *o) { if (i >= p->count) return false; *o = p->data[i]; return true; }
bool rlp_storage_sd_available(void) { return false; }
bool rlp_sys_shred_file(const char *p) { (void)p; return true; }
#define WIFI "Test-Wifi-Password-1"
esp_err_t rlp_plain_read(rlp_secret_t id, void *out, size_t *len) {
    if (id != RLP_SECRET_NETS) return ESP_ERR_NOT_FOUND;
    rlp_secret_nets_t *n = out;
    memset(n, 0, sizeof(*n));
    n->count = 1;
    strcpy(n->nets[0].password, WIFI);
    *len = sizeof(*n);
    return ESP_OK;
}

static void again(void) {
    s_did[0] = '\0';
    s_job = RLP_VJOB_NONE;
    s_done = s_leaving = s_ui_clean = s_moved = s_allow_old = false;
    s_von = s_vlocked = s_want_scrub = s_claimed = s_no_task = s_no_part = s_read_fails = false;
    s_claim_ok = true;
    s_job_err = s_init_err = ESP_OK;
    s_task = NULL;
    s_hook = NULL;
    s_zeroed = 0;
    s_heap_blocks = s_busy_for = 0;
    memset(&s_ota, 0, sizeof(s_ota));
    memset(&s_plan, 0, sizeof(s_plan));
}
static void run_task(void) { TaskFunction_t f = s_task; s_task = NULL; CHECK(f != NULL); if (f) f(s_task_arg); }

static void test_start(void) {
    again();
    rlp_vault_seed();
    CHECK(DID("seed") && s_random_on == 0);

    again(); /* Off and nothing to clean: only the hook, because the vault can be turned on later */
    rlp_vault_boot();
    CHECK(s_hook && !DID("nvs_close") && !DID("scrub_done"));

    memset(s_nvs, 0xFF, sizeof(s_nvs));
    memset(s_files, 0xFF, sizeof(s_files));
    again(); /* A network was forgotten, vault off: only the settings, closed meanwhile */
    s_want_scrub = true;
    memset(s_files, 0x11, 256);
    rlp_vault_boot();
    CHECK(before("nvs_close", "nvs_open") && before("nvs_open", "scrub_done") && s_files[0] == 0x11);

    again(); /* Not finished: once more at the next start */
    s_want_scrub = s_no_part = true;
    rlp_vault_boot();
    CHECK(DID("nvs_open") && !DID("scrub_done") && s_hook);
    again();
    s_want_scrub = true;
    s_init_err = ESP_FAIL;
    rlp_vault_boot();
    CHECK(!DID("scrub_done"));
    again();
    s_want_scrub = s_von = s_read_fails = true;
    rlp_vault_boot();
    CHECK(!DID("scrub_done"));
    memset(s_files, 0xFF, sizeof(s_files));
}

static void test_jobs(void) {
    rlp_vault_result_t r;
    again();
    s_von = s_vlocked = true;
    CHECK(!rlp_vault_net_ok());
    CHECK(rlp_vault_job_start(RLP_VJOB_UNLOCK, "first words", NULL) == ESP_OK);
    CHECK(rlp_vault_job_start(RLP_VJOB_UNLOCK, "again", NULL) == ESP_ERR_INVALID_STATE && rlp_vault_job_busy());
    CHECK(!rlp_vault_job_take(&r));
    s_zeroed = 0;
    run_task();
    CHECK(DID("unlock") && !strcmp(s_pass_a, "first words") && s_zeroed >= sizeof(args_t) && !DID("web_stop"));
    CHECK(rlp_vault_job_start(RLP_VJOB_UNLOCK, "again", NULL) == ESP_ERR_INVALID_STATE); /* Nobody has seen the result */
    CHECK(rlp_vault_job_take(&r) && r.job == RLP_VJOB_UNLOCK && r.err == ESP_OK && !rlp_vault_job_take(&r));
    s_vlocked = false;
    CHECK(rlp_vault_net_ok());

    s_did[0] = '\0';
    CHECK(rlp_vault_job_start(RLP_VJOB_CHANGE, "old one", "new one") == ESP_OK);
    run_task();
    CHECK(before("web_stop", "change") && before("change", "release") && !strcmp(s_pass_b, "new one") && !s_claimed);
    CHECK(rlp_vault_job_take(&r) && r.err == ESP_OK && rlp_vault_net_ok());

    s_did[0] = '\0'; /* Something else uses the flash: nothing is touched */
    s_claim_ok = false;
    CHECK(rlp_vault_job_start(RLP_VJOB_OFF, "x", NULL) == ESP_OK);
    run_task();
    CHECK(rlp_vault_job_take(&r) && r.err == ESP_ERR_NOT_FINISHED && !DID("turn_off") && !DID("web_stop") && !DID("release"));
    s_claim_ok = true;

    s_did[0] = '\0'; /* Wrong passphrase: the networks are not written anywhere */
    s_job_err = ESP_ERR_INVALID_CRC;
    CHECK(rlp_vault_job_start(RLP_VJOB_OFF, "x", NULL) == ESP_OK);
    run_task();
    CHECK(rlp_vault_job_take(&r) && r.err == ESP_ERR_INVALID_CRC && DID("turn_off") && !DID("save_nets") && DID("release"));
    s_job_err = ESP_OK;
    s_did[0] = '\0';
    CHECK(rlp_vault_job_start(RLP_VJOB_OFF, "x", NULL) == ESP_OK);
    run_task();
    CHECK(rlp_vault_job_take(&r) && before("turn_off", "save_nets"));

    again(); /* Locked: only unlocking is possible */
    s_von = s_vlocked = true;
    CHECK(rlp_vault_job_start(RLP_VJOB_OFF, "x", NULL) == ESP_OK);
    run_task();
    CHECK(rlp_vault_job_take(&r) && r.err == ESP_ERR_INVALID_STATE && !DID("turn_off"));

    again(); /* No task: the passphrase does not stay in memory */
    s_no_task = true;
    CHECK(rlp_vault_job_start(RLP_VJOB_ON, "x", NULL) == ESP_ERR_NO_MEM && s_zeroed >= sizeof(args_t) && !rlp_vault_job_busy());
}

static void test_turn_on(void) {
    rlp_vault_result_t r;
    memset(s_space, 0xFF, sizeof(s_space));
    strcpy((char *)s_space + 0x1100, WIFI);   /* In the installed app */
    strcpy((char *)s_space + 0x100FF8, WIFI); /* In unused space, across two sectors */
    strcpy((char *)s_space + 0x205000, WIFI); /* In the data of the app */
    again();
    s_ota.alt_img_valid = true;
    s_ota.alt_used_bytes = 0x20000;
    s_plan.count = 1;
    s_plan.data[0].offset = 0x200000;
    s_plan.data[0].size = 0x10000;
    CHECK(rlp_vault_job_start(RLP_VJOB_ON, "words", NULL) == ESP_OK);
    run_task();
    CHECK(rlp_vault_job_take(&r) && r.err == ESP_OK && r.copies == 2U);
    CHECK(s_space[0x100FF8] == 0xFF && s_space[0x101000] == 0xFF);
    CHECK(!strcmp((char *)s_space + 0x1100, WIFI) && !strcmp((char *)s_space + 0x205000, WIFI));
    CHECK(before("web_stop", "turn_on") && !rlp_vault_net_ok()); /* No network until the restart */

    again();
    s_job_err = ESP_FAIL;
    CHECK(rlp_vault_job_start(RLP_VJOB_ON, "words", NULL) == ESP_OK);
    run_task();
    CHECK(rlp_vault_job_take(&r) && r.err == ESP_FAIL && rlp_vault_net_ok()); /* Nothing changed: go on */
}

static void test_leave(void) {
    again(); /* Vault off: as before, at once */
    rlp_vault_boot();
    if (!setjmp(s_off)) { rlp_vault_restart(); CHECK(!"no restart"); }
    CHECK(DID("restart") && !DID("forget") && !DID("web_stop") && s_zeroed == 0U);

    again();
    s_von = true;
    rlp_vault_boot();
    s_busy_for = 5; /* A request with the token is still running */
    s_heap_blocks = 3;
    rlp_vault_restart();
    CHECK(rlp_vault_leaving() && !rlp_vault_net_ok() && !DID("restart"));
    CHECK(rlp_vault_job_start(RLP_VJOB_UNLOCK, "x", NULL) == ESP_ERR_INVALID_STATE);
    rlp_vault_ui_clean();
    s_zeroed = 0;
    if (!setjmp(s_off)) { run_task(); CHECK(!"no restart"); }
    CHECK(s_busy_for <= 0 && before("web_stop", "net_off") && before("net_off", "forget_key"));
    CHECK(before("forget_key", "restart") && before("forget_nets", "restart") && before("forget_ap", "restart") &&
          before("forget_pin", "restart") && before("forget_tls", "restart"));
    CHECK(s_zeroed == 6000U); /* All free memory */

    again(); /* The screen does not answer, the request does not end: it leaves all the same */
    s_von = true;
    rlp_vault_boot();
    s_busy_for = 100000;
    rlp_vault_restart();
    if (!setjmp(s_off)) { run_task(); CHECK(!"no restart"); }
    CHECK(before("forget_key", "restart"));

    again(); /* No memory for the task */
    s_von = s_no_task = true;
    rlp_vault_boot();
    if (!setjmp(s_off)) { rlp_vault_restart(); CHECK(!"no restart"); }
    CHECK(before("forget_key", "restart") && before("forget_tls", "restart"));
}

static void test_launchers(void) {
    static const char mark[] = "OverSeer vault rec ";
    memset(s_space, 0xFF, sizeof(s_space));
    again();
    CHECK(rlp_vault_check_launcher(&k_slot, 0x10000) == ESP_OK); /* Off */
    s_von = true;
    CHECK(rlp_vault_check_launcher(&k_slot, 0x10000) == ESP_ERR_INVALID_VERSION);
    memcpy(s_space + 0x4FF9, mark, sizeof(mark)); /* Across two sectors */
    CHECK(rlp_vault_check_launcher(&k_slot, 0x10000) == ESP_OK && rlp_vault_check_launcher(&k_slot, 0) == ESP_OK);
    CHECK(rlp_vault_check_launcher(&k_slot, 0x5000) == ESP_ERR_INVALID_VERSION); /* Behind the end of the image */
    s_read_fails = true;
    CHECK(rlp_vault_check_launcher(&k_slot, 0x10000) == ESP_FAIL);
    s_read_fails = false;
    memset(s_space, 0xFF, sizeof(s_space));
    rlp_vault_allow_old(true);
    CHECK(rlp_vault_check_launcher(&k_slot, 0x10000) == ESP_OK);
    rlp_vault_allow_old(false); /* It did not start: the next one is checked again */
    CHECK(rlp_vault_check_launcher(&k_slot, 0x10000) == ESP_ERR_INVALID_VERSION);
}

int main(void) {
    test_start();
    test_jobs();
    test_turn_on();
    test_leave();
    test_launchers();
    if (!s_failed) printf("vault board: all checks passed\n");
    return s_failed != 0;
}
