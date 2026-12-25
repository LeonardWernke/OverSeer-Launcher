/* PC test: the console of a board without a screen. */
#include <stdio.h>
#include <string.h>
#include "console_logic.h"

static int s_bad;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); ++s_bad; } } while (0)

static rlp_con_line_t l;
static rlp_con_ev_t feed(const char *s) {
    rlp_con_ev_t e = RLP_CON_NOTHING;
    while (*s) e = rlp_con_feed(&l, (uint8_t)*s++);
    return e;
}

int main(void) {
    rlp_con_clear(&l);
    CHECK(feed("status\n") == RLP_CON_DONE && !strcmp(l.text, "status"));
    rlp_con_clear(&l);
    CHECK(feed("a\r") == RLP_CON_DONE);
    rlp_con_clear(&l);
    CHECK(feed("ab\x7f" "c\b\b\b\bd\n") == RLP_CON_DONE && !strcmp(l.text, "d"));
    rlp_con_clear(&l);
    CHECK(feed("x\xC3\xA4\x7f\n") == RLP_CON_DONE && !strcmp(l.text, "x")); /* One letter of two bytes */
    rlp_con_clear(&l);
    CHECK(feed("secret\x03") == RLP_CON_CANCEL && l.text[0] == '\0');
    rlp_con_clear(&l);
    for (unsigned i = 0; i < RLP_CON_LINE_MAX; ++i) rlp_con_feed(&l, 'a');
    CHECK(feed("\n") == RLP_CON_DONE && strlen(l.text) == RLP_CON_LINE_MAX);
    rlp_con_clear(&l);
    for (unsigned i = 0; i < 1000U; ++i) rlp_con_feed(&l, 'a');
    CHECK(feed("\n") == RLP_CON_LONG);
    CHECK(feed("ok\n") == RLP_CON_DONE && !strcmp(l.text, "ok"));

    char t[40], *arg;
    strcpy(t, "join  My Net  ");
    CHECK(rlp_con_is(t, "join", &arg) && !strcmp(arg, "My Net"));
    strcpy(t, "joint");
    CHECK(!rlp_con_is(t, "join", &arg));
    strcpy(t, "help");
    CHECK(rlp_con_is(t, "help", &arg) && arg[0] == '\0');

    uint32_t p = 0;
    int8_t pins[4];
    CHECK(rlp_con_parse_pins("18 19 23 5", false, &p) && p != 0U && rlp_con_unpack_pins(p, false, pins));
    CHECK(pins[0] == 18 && pins[1] == 19 && pins[2] == 23 && pins[3] == 5);
    CHECK(!rlp_con_parse_pins("18 18 23 5", false, &p) && !rlp_con_parse_pins("18 19 23", false, &p));
    CHECK(!rlp_con_parse_pins("6 19 23 5", false, &p));  /* Flash */
    CHECK(!rlp_con_parse_pins("34 19 23 5", false, &p)); /* Can only read */
    CHECK(!rlp_con_parse_pins("18 19 23 99", false, &p) && !rlp_con_parse_pins("a b c d", false, &p));
    CHECK(!rlp_con_unpack_pins(0, false, pins));

    rlp_con_plain(t, sizeof(t), "\n@ok fake\x1b[2J");
    CHECK(!strchr(t, '\n') && !strchr(t, '\x1b') && t[0] != '@');

    printf(s_bad ? "%d FAILED\n" : "console_logic: all tests passed\n", s_bad);
    return s_bad != 0;
}
