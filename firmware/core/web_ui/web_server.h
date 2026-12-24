#pragma once
#include <stdbool.h>
#include "esp_err.h"

void        rlp_web_init_pin(void);
void        rlp_web_reload_pin(void);
bool        rlp_web_is_custom_pin(void);
const char *rlp_web_get_admin_pin(void);
esp_err_t   rlp_web_start(void);
void        rlp_web_stop(void);
void        rlp_web_sign_out(void); /* Every open page has to enter the PIN again */
bool        rlp_web_is_running(void);
