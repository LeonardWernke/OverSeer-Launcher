#pragma once
/* The console without its hardware, tested on the PC (tests/test_console_logic.c). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RLP_CON_LINE_MAX 200U

typedef struct {
    char   text[RLP_CON_LINE_MAX + 1U];
    size_t len;
    bool   too_long;
    bool   last_cr;
} rlp_con_line_t;

typedef enum {
    RLP_CON_NOTHING = 0,
    RLP_CON_CHAR,   /* Taken: echo it */
    RLP_CON_BACK,   /* The last character went */
    RLP_CON_DONE,   /* The line is complete: text, without the end */
    RLP_CON_LONG,   /* The line was too long and is dropped */
    RLP_CON_CANCEL, /* Ctrl+C or Esc */
} rlp_con_ev_t;

rlp_con_ev_t rlp_con_feed(rlp_con_line_t *l, uint8_t c);
/* Overwrites the text too: it may be a password. */
void rlp_con_clear(rlp_con_line_t *l);

/* line is cmd, or cmd and something behind it. *arg: what is behind it, without spaces around it. */
bool rlp_con_is(char *line, const char *cmd, char **arg);

/* "18 19 23 5": SCK, MISO, MOSI, CS. False: not four different pins that a card can use on this chip.
 * *packed is for the settings. 0 there means no card. */
bool rlp_con_parse_pins(const char *s, bool s3, uint32_t *packed);
bool rlp_con_unpack_pins(uint32_t packed, bool s3, int8_t out[4]);

/* A name from outside, such as of a network, must not look like another answer of the console. */
void rlp_con_plain(char *out, size_t cap, const char *in);
