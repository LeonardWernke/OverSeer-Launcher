#pragma once
/* Launcher options in NVS namespace "seer_pref". Reads are cached. */
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* Values of RLP_PREF_APP_MON */
#define RLP_APP_MON_OFF 0U
#define RLP_APP_MON_USB 1U
#define RLP_APP_MON_NET 2U /* Also over the Wi-Fi of the app, if it is one that can (app_net.h) */

typedef enum {
    RLP_PREF_AUTOSTART = 0,  /* 0 off, else seconds to wait at power-on before the app starts */
    RLP_PREF_KEEP_DATA,      /* Save app data to SD when another app replaces it (default 1) */
    RLP_PREF_ALL_FILES,      /* File list shows all files, not only .bin (default 1) */
    RLP_PREF_HOTSPOT,        /* Web access over the board's own Wi-Fi (default 0) */
    RLP_PREF_TIME_ZONE,      /* Number in the zone list of clock_logic.c (default 0 = UTC) */
    RLP_PREF_CLOCK_12H,      /* 1 = 12-hour clock (default 0) */
    RLP_PREF_TURN_APPS,      /* 1 = turn the picture of newly installed apps by 180 degrees (default 0) */
    RLP_PREF_PRIVATE_MAC,    /* 1 = made-up hardware address, another one in each Wi-Fi network (default 1) */
    RLP_PREF_AUTO_CLOCK,     /* 1 = get the time from the internet when Wi-Fi connects (default 1) */
    RLP_PREF_LCD_COLORS,     /* Bit 0: invert the colours, bit 1: change over red and blue (default 0) */
    RLP_PREF_UPRIGHT,        /* 1 = picture upright, 240 wide (default 0) */
    RLP_PREF_KEEP_APPS,      /* Keep a copy of installed apps in /firmware on SD (default 1) */
    RLP_PREF_START_EYE,      /* 1 = eye animation after power-on, RESET and at the first start (default 1) */
    RLP_PREF_STARTED,        /* 1 = this board has started before (default 0) */
    RLP_PREF_IDLE_EYE,       /* 1 = a dim eye instead of a dark screen when the display sleeps (default 0) */
    RLP_PREF_APP_WIFI,       /* 0 = newly installed apps cannot start Wi-Fi (default 1) */
    RLP_PREF_APP_BT,         /* 0 = the same for Bluetooth (default 1) */
    RLP_PREF_LIVE,           /* The screen on the web page: 0 off, 1 view, 2 with mouse and keyboard (default 2) */
    RLP_PREF_APP_LED,        /* 0 = apps cannot switch the coloured light on (default 1) */
    RLP_PREF_APP_MON,        /* RLP_APP_MON_...: newly installed apps get the monitor: screen over USB, way back (default 0) */
    RLP_PREF_LCD_BOOST,      /* 1 = the display finds its fastest safe speed at the start (default 1) */
    RLP_PREF_LCD_BUS,        /* What it found for the bus: 0 not tested, 1 fast, 2 standard (default 0) */
    RLP_PREF_VAULT_IDLE,     /* Lock the vault after this many minutes without use, 0 = never (default 0) */
    RLP_PREF_APP_TOUCH,      /* 1 = the monitor in newly installed apps takes touches from the browser (default 0) */
    RLP_PREF_BOARD,          /* The board that was found, see rlp_board_pack() (default 0 = none yet) */
    RLP_PREF_SD_PINS,        /* Without a screen: SCK, MISO, MOSI, CS of the SD card, one byte each, 0 = no card (default 0) */
    RLP_PREF_BOOT_CTRL,      /* 1 = BOOT always moves and presses, 0 = it switches the display off (default 0) */
    RLP_PREF_MSG_TIME,       /* Messages stay: 0 for 3.5 s, 1 for 10 s, 2 until the next touch (default 0) */
    RLP_PREF_STEADY,         /* 1 = a touch must stay for a moment, for hands that shake (default 0) */
    RLP_PREF_COUNT
} rlp_pref_t;

void      rlp_pref_init(void);
uint32_t  rlp_pref_get(rlp_pref_t p);
esp_err_t rlp_pref_set(rlp_pref_t p, uint32_t value);
