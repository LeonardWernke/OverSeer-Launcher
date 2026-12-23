#pragma once
/*
 * App space: everything behind the launcher (0x170000 to the end of flash) belongs to one app
 * and its data partitions. The partition table is rewritten for each app. If power fails during
 * the write, the bootloader puts the built-in default table back.
 */
#include <stdbool.h>
#include <stdint.h>
#include "app_manager/app_space_logic.h"
#include "esp_err.h"
#include "esp_partition.h"

#define RLP_SPACE_APP_NVS "appnvs" /* Name of the app's settings partition while the launcher runs */

/* Call before nvs_flash_init(). */
void rlp_space_claim_nvs(void);

/* Call once, before the other slot is inspected. Repairs a table that lost the app's data parts. */
esp_err_t rlp_space_init(void);

/* True on the OverSeer layout. On older layouts apps get no data partitions. */
bool rlp_space_supported(void);

/* ota_1 seen as the whole app space. All staging writes go through it. */
const esp_partition_t *rlp_space_region(void);

/* Layout in use now. */
void rlp_space_current(rlp_space_plan_t *out);

/* Write the table for a plan made by rlp_space_plan(). Same plan: nothing is written. */
esp_err_t rlp_space_apply(const rlp_space_plan_t *plan);

/* False with a bootloader that cannot repair the table: apps then get no partitions of their own. */
bool rlp_space_can_write(void);

/* The settings partition of the app keeps its content while the same app (by name) comes back. */
bool      rlp_space_nvs_is_of(const char *name);
esp_err_t rlp_space_nvs_forget(void);            /* Its content is no longer usable */
esp_err_t rlp_space_nvs_clear(const char *name); /* Empty it. name: the new owner, or NULL */

/* Open the settings of the installed app as RLP_SPACE_APP_NVS. False: it shares the launcher's. */
bool rlp_space_nvs_open(void);
void rlp_space_nvs_close(void);

/* One app slot over the whole space, no data partitions (needed before a launcher update). */
esp_err_t rlp_space_reset(void);
