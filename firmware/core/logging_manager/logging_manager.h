#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define RLP_LOG_RING_CAP   24
#define RLP_LOG_MSG_MAX    96

typedef enum {
    RLP_LOG_INFO = 0,
    RLP_LOG_WARN = 1,
    RLP_LOG_ERR  = 2,
} rlp_log_level_t;

typedef struct {
    uint32_t        uptime_ms;
    rlp_log_level_t level;
    char            tag[16];
    char            msg[RLP_LOG_MSG_MAX];
} rlp_log_entry_t;

void rlp_log_init(void);
void rlp_log_event(rlp_log_level_t level, const char *tag, const char *fmt, ...);
void rlp_log_enable_file(bool enabled);
size_t rlp_log_count(void);
bool rlp_log_get(size_t index_from_oldest, rlp_log_entry_t *out);
void rlp_log_clear_ram(void);
