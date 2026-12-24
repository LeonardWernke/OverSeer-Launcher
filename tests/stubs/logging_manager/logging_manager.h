#pragma once
#define RLP_LOG_INFO 0
#define RLP_LOG_WARN 1
void rlp_log_event(int level, const char *tag, const char *fmt, ...);
#define RLP_LOG_ERR  2
