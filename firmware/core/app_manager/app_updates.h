#pragma once
/* Looks for newer versions of the installed app and of all apps in /firmware whose origin is known.
 * Asks at most once a day for each app, and at once for an app it does not know yet. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

void      rlp_upd_tick(bool idle); /* About every second. `idle`: a check may start now */
esp_err_t rlp_upd_check_now(void); /* Asks the internet again for all of them */
bool      rlp_upd_busy(void);
/* A finished check that has something to show, once. */
bool      rlp_upd_take_event(void);
/* The files on the card have changed: compare again. Asks the internet only for new apps. */
void      rlp_upd_files_changed(void);

uint8_t   rlp_upd_count(void);                                     /* Files on the card with an update */
bool      rlp_upd_names(char *out, size_t cap);                    /* "One, Two". False: none */
bool      rlp_upd_of_file(const char *file, char version[24]);
bool      rlp_upd_of_installed(const char *fid, char version[24], char date[11]);
/* Puts the update of one file on the download list, NULL: of all. Returns how many. */
uint8_t   rlp_upd_download(const char *file);
