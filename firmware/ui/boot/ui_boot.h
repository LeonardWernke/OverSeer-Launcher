#pragma once
#include <stdbool.h>
#include <stdint.h>

void rlp_ui_boot_show(const char *version, const char *hw_id);
void rlp_ui_boot_update(uint8_t percent, const char *status_text);
/* The eye, until it is over or somebody touches the screen. True: BOOT was pressed, the wish for Recovery. */
bool rlp_ui_boot_finish(void);
/* Call after another screen replaced the boot screen: its widgets are gone. */
void rlp_ui_boot_forget(void);

/* The eye on an otherwise empty screen, instead of a dark one. LVGL draws nothing between begin and
 * end. False: not enough memory. */
bool rlp_ui_idle_eye_begin(void);
void rlp_ui_idle_eye_frame(void); /* Call it often, it keeps its own pace */
void rlp_ui_idle_eye_end(void);
