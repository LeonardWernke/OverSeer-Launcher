#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    const char *url;
    const char *user_agent;
    const char *accept;
    const char *auth_bearer;
    uint32_t    timeout_ms;
    uint16_t    buf_size;
    uint8_t     max_retries;
    uint32_t    expected_size; /* 0 = unknown until Content-Length */
    uint32_t    resume_from;
    void       *user;
    void      (*on_header)(void *user, const char *key, const char *val);
    void      (*on_status)(void *user, int status, uint32_t total_len);
    bool      (*on_data)(void *user, const uint8_t *data, size_t len);
    bool      (*should_cancel)(void *user);
} rlp_http_stream_cfg_t;

typedef struct {
    int      last_status;
    uint32_t total_len;
    uint32_t received;
    bool     cancelled;
    bool     aborted;
    char     err[48];
} rlp_http_stream_res_t;

/* Start SNTP once and wait up to wait_ms for a valid wall clock (required by TLS). */
bool rlp_http_ensure_sntp(uint32_t wait_ms);
/* Call after RLP_PREF_AUTO_CLOCK has changed. */
void rlp_http_clock_changed(void);

/* HTTPS-only streaming GET with cert bundle, up to 5 redirects, and Range resume. */
esp_err_t rlp_http_stream_get(const rlp_http_stream_cfg_t *cfg, rlp_http_stream_res_t *res);
