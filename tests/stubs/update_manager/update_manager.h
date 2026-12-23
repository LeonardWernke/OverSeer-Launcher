#pragma once
/* Kept outside NVS: a wipe that loses power goes on at the next start.
 * The values are 1 + a sum of these choices. */
#define RLP_WIPE_DECOY   1U
#define RLP_WIPE_CARD    2U /* The whole SD card, too */
#define RLP_WIPE_DISABLE 4U /* Then the launcher itself */
#define RLP_WIPE_MARK(choices)   ((rlp_wipe_mark_t)(1U + (choices)))
#define RLP_WIPE_MARK_HAS(m, c)  ((m) != RLP_WIPE_MARK_NONE && ((((unsigned)(m)) - 1U) & (c)) != 0U)
typedef enum { RLP_WIPE_MARK_NONE = 0, RLP_WIPE_MARK_FIRST = 1, RLP_WIPE_MARK_LAST = 8 } rlp_wipe_mark_t;
rlp_wipe_mark_t rlp_update_get_wipe_mark(void);
