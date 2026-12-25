#pragma once

#include "app_manager/app_rules_logic.h"
#include "esp_err.h"

/* Kept in the settings memory by the name of the app or its file, so the choice stays through updates. */
uint8_t   rlp_rule_get(const char *name);
/* ESP_ERR_INVALID_ARG: name without a letter or number. ESP_ERR_NO_MEM: the list is full of blocked apps. */
esp_err_t rlp_rule_set(const char *name, uint8_t flags);
/* A file got a new name: its choice goes with it. */
void      rlp_rule_rename(const char *from, const char *to);
