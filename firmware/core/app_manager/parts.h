#pragma once
/* Programs that OverSeer adds to apps: the loader for large apps, the monitor and its Wi-Fi module. They are
 * needed only while an app is installed, so they lie on the SD card and not in the launcher. The launcher
 * knows their SHA-256 and uses nothing else. Without the file it gets it from the GitHub release. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { RLP_PART_LOADER = 0, RLP_PART_MONITOR, RLP_PART_NET, RLP_PART_COUNT } rlp_part_t;

/* The whole part, for free(). NULL: not there, damaged, or not enough memory. */
void *rlp_part_load(rlp_part_t id);
/* Are these the bytes of the part? */
bool  rlp_part_is(rlp_part_t id, const uint8_t sha[32]);
/* Gets the file if the card has none. Waits for the network, so only from a task of its own, and not from
 * inside another request. True: the file is there and right. */
bool  rlp_parts_ensure(bool (*should_stop)(void *), void *user);
/* Call it about every second while nothing else runs: gets a missing file once, in the background. */
void  rlp_parts_tick(void);
