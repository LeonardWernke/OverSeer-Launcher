#pragma once
typedef enum { RLP_WIPE_MARK_NONE = 0, RLP_WIPE_MARK_PLAIN, RLP_WIPE_MARK_DECOY,
               RLP_WIPE_MARK_PLAIN_CARD, RLP_WIPE_MARK_DECOY_CARD /* The whole SD card, too */ } rlp_wipe_mark_t;
rlp_wipe_mark_t rlp_update_get_wipe_mark(void);
