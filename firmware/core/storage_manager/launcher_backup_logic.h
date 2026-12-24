#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RLP_BKP_MAX_KEEP       2U
#define RLP_BKP_NAME_MAX       63U
#define RLP_BKP_SHA256_LEN     32U
#define RLP_BKP_MAX_ATTEMPTS   3U
#define RLP_BKP_RECORD_MAGIC   0x524C424BU /* "RLBK" */
#define RLP_BKP_RECORD_VERSION 1U
#define RLP_BKP_STORE_MAX_ENC  256U

typedef struct {
    char     name[RLP_BKP_NAME_MAX + 1U];
    uint32_t size_bytes;
    uint8_t  sha256[RLP_BKP_SHA256_LEN];
} rlp_bkp_record_t;

typedef struct {
    uint8_t          count;
    rlp_bkp_record_t entries[RLP_BKP_MAX_KEEP];
} rlp_bkp_store_t;

typedef enum {
    RLP_MOVE_HOME_NO = 0,
    RLP_MOVE_HOME_WAIT_HEALTHY,
    RLP_MOVE_HOME_DO_MOVE,
    RLP_MOVE_HOME_TOO_BIG,
    RLP_MOVE_HOME_MAX_ATTEMPTS,
} rlp_move_home_decision_t;

bool rlp_layout_is_home(uint32_t ota0_size, uint32_t ota1_size);

rlp_move_home_decision_t rlp_move_home_decide(bool is_home_layout,
                                              uint8_t running_slot,
                                              bool pending_verify,
                                              uint32_t attempts,
                                              uint32_t image_len,
                                              uint32_t home_size);

const char *rlp_move_home_decision_str(rlp_move_home_decision_t decision);

bool rlp_bkp_build_filename(const char *version,
                            uint32_t build_num,
                            char *out,
                            size_t out_sz);

/* The nth launcher with the same version and build: "launcher-2.5.0-2-b250.bin". nth 1: the plain name. */
#define RLP_BKP_SAME_MAX 9U
bool rlp_bkp_build_filename_nth(const char *version, uint32_t build_num, unsigned nth, char *out, size_t out_sz);

bool rlp_bkp_name_matches(const char *name);

bool rlp_bkp_parse_filename(const char *name,
                            char *out_ver,
                            size_t ver_sz,
                            uint32_t *out_build);

void rlp_bkp_store_upsert(rlp_bkp_store_t *store, const rlp_bkp_record_t *rec);

int rlp_bkp_store_find_sha(const rlp_bkp_store_t *store,
                           const uint8_t sha256[RLP_BKP_SHA256_LEN]);

int rlp_bkp_store_find_name(const rlp_bkp_store_t *store, const char *name);

size_t rlp_bkp_store_encode(const rlp_bkp_store_t *store,
                            uint8_t *out,
                            size_t out_cap);

bool rlp_bkp_store_decode(const uint8_t *in,
                          size_t in_len,
                          rlp_bkp_store_t *out);

#ifdef __cplusplus
}
#endif
