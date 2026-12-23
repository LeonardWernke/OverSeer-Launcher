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
    const char *etag; /* With resume_from: go on only if the server still has this file */
    bool        background; /* Pauses while any other request runs, if the server can resume */
} rlp_http_stream_cfg_t;

typedef struct {
    int      last_status;
    uint32_t total_len;
    uint32_t received;
    bool     cancelled;
    bool     aborted;
    bool     changed;  /* Resume impossible: the server has another file now, or cannot resume */
    char     etag[64]; /* Of the file, "" if the server gave none that is good for a resume */
    char     err[48];
} rlp_http_stream_res_t;

/* At the start, before the first request. */
void rlp_http_stream_init(void);
/* Around any other secure request: most boards have memory for one at a time. */
void rlp_http_turn_take(void);
void rlp_http_turn_give(void);
/* Enough free memory for one more beside a running one? */
/* A request needs the memory of the web server. */
bool rlp_http_wants_web_off(void);
/* Call it about every second, not from a request: ends connections that stand still. */
void rlp_http_stream_watch(void);
bool rlp_http_room_for_two(void);

/* Start SNTP once and wait up to wait_ms for a valid wall clock (required by TLS). */
bool rlp_http_ensure_sntp(uint32_t wait_ms);
/* Call after RLP_PREF_AUTO_CLOCK has changed. */
void rlp_http_clock_changed(void);

/* HTTPS-only streaming GET with cert bundle, up to 5 redirects, and Range resume. */
esp_err_t rlp_http_stream_get(const rlp_http_stream_cfg_t *cfg, rlp_http_stream_res_t *res);
