#pragma once
/* Shared by the launcher and the loader (loader/main.c). Everything here is stored on boards:
 * change the magic when the layout of the structure changes. */
#include <stdint.h>

/* Flash layout while a large app is installed. The start slot holds the launcher or the app. */
#define LDR_SLOT_OFFSET  0x10000U
#define LDR_HEAD_MAX     0x160000U /* The app's first bytes share this space with the launcher */
#define LDR_PART_OFFSET  0x3F0000U
#define LDR_PART_SIZE    0x10000U
#define LDR_DESC_OFFSET  0xE000U   /* In the loader partition: two sectors, the newer valid one counts */
#define LDR_SECTOR       0x1000U

/* 8.3 names, because the loader reads only those. */
#define LDR_DIR          "OVERSEER"
#define LDR_HOME_FILE    "HOME.BIN"
#define LDR_APP_FILE     "APP.BIN"

/* Messages in RTC_CNTL_STORE0_REG. The bootloader uses 0xC7 and 0xC8 (launcher_return.c). */
#define LDR_NOTE_GO_APP  0xC9A55A01U
#define LDR_NOTE_COLD    0xCB000001U /* The launcher is back after RESET or power-on */
#define LDR_NOTE_FAILED  0xCA000000U /* Plus one of ldr_err_t */

typedef enum {
    LDR_OK = 0,
    LDR_ERR_CARD,
    LDR_ERR_HOME_FILE,
    LDR_ERR_APP_FILE,
    LDR_ERR_FLASH,
} ldr_err_t;

#define LDR_DESC_MAGIC   0x31444C4FU /* "OLD1" */

typedef struct {
    uint32_t magic;
    uint32_t seq;
    uint32_t home_len;
    uint8_t  home_sha[32];
    uint32_t app_len;     /* Whole app image */
    uint32_t head_len;    /* The part of it that is on the card */
    uint8_t  head_sha[32];
    char     app_name[32];
    char     app_version[32];
    uint8_t  madctl;      /* Screen rotation */
    uint8_t  reserved;
    uint16_t bg, text, accent;
    uint32_t crc;         /* CRC-32 of everything before */
} ldr_desc_t;
