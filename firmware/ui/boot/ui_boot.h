#pragma once
#include <stdint.h>

void rlp_ui_boot_show(const char *version, const char *hw_id);
void rlp_ui_boot_update(uint8_t percent, const char *status_text);
void rlp_ui_boot_finish(void);
/* Call after another screen replaced the boot screen: its widgets are gone. */
void rlp_ui_boot_forget(void);
