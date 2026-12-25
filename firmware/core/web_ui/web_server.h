#pragma once
#include <stdbool.h>
#include "esp_err.h"

void        rlp_web_init_pin(void);
void        rlp_web_reload_pin(void);
/* Since somebody changed something on the web page. */
uint32_t    rlp_web_idle_ms(void);
/* The vault is open: takes the PIN from it. The wait after wrong PINs stays. */
void        rlp_web_vault_opened(void);
void        rlp_web_forget_secrets(void);
bool        rlp_web_is_custom_pin(void);
const char *rlp_web_get_admin_pin(void);
esp_err_t   rlp_web_start(void);
void        rlp_web_stop(void);
/* The relay (network_manager/relay.h) reaches the page at port 80 of 127.0.0.1. For all others port 80 only points to HTTPS. */
void rlp_web_relay_door(bool open);
void        rlp_web_sign_out(void); /* Every open page has to enter the PIN again */
bool        rlp_web_is_running(void);
