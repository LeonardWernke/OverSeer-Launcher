#pragma once
/*
 * Large apps. An app that does not fit behind the launcher also gets the launcher's own space.
 * While it runs, the launcher is only on the SD card; the loader (loader/main.c) swaps the two.
 *
 *   0x010000  launcher, or the first 1408 KB of the app (both copies are on the card)
 *   0x170000  rest of the app, its data partitions
 *   0x3DB000  the app's settings
 *   0x3E0000  launcher files (moved here from 0x160000)
 *   0x3F0000  loader
 */
#include <stdbool.h>
#include <stdio.h>
#include "../../../loader/loader_desc.h"
#include "esp_err.h"

#define RLP_WIDE_APP_PATH  "/sdcard/overseer/APP.BIN"
#define RLP_WIDE_HOME_PATH "/sdcard/overseer/HOME.BIN"

/* A card is there and the bootloader is new enough. */
bool rlp_wide_possible(void);

/* Its loader is in flash or on the card. Without it an install would fail at its end. */
bool rlp_wide_has_loader(void);

/* Space for an app and its data: more when large apps are possible. */
uint32_t rlp_wide_max_bytes(void);

/* The installed large app. False: none. */
bool rlp_wide_app(ldr_desc_t *out);

/* New file for the first part of the app. NULL: no card or not enough space. */
FILE *rlp_wide_create(void);

/* Last step of an install: writes the loader, the launcher copy and the description. */
esp_err_t rlp_wide_finish(const ldr_desc_t *app);

/* Before the start: the launcher on the card must be the one that runs now. */
esp_err_t rlp_wide_prepare_start(void);

/* The large app is gone. */
void rlp_wide_forget(void);
