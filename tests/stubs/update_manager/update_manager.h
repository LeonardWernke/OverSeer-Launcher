#pragma once
typedef enum { RLP_WIPE_MARK_NONE = 0, RLP_WIPE_MARK_PLAIN, RLP_WIPE_MARK_DECOY } rlp_wipe_mark_t;
rlp_wipe_mark_t rlp_update_get_wipe_mark(void);
