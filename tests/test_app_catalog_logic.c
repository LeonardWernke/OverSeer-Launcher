#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_manager/app_catalog_logic.h"
#include "board.h"

static void test_list_split_every_byte(void) {
    const char *json =
        "{\"page\":1,\"page_size\":20,\"total\":3,\"items\":["
        "{\"fid\":\"f1\",\"name\":\"Tool\\u0020One\\n\",\"author\":\"Alice\",\"star\":5},"
        "{\"fid\":\"f2\",\"name\":\"App \\\"Two\\\"\",\"author\":\"B\\u0007ob\",\"extra\":{\"name\":\"BAD\"}},"
        "{\"fid\":\"f3\",\"name\":\"Third\",\"author\":\"Cat\"}"
        "]}";
    size_t len = strlen(json);

    /* Feed 1 byte at a time. */
    rlp_cat_l_item_t items[2];
    rlp_cat_parser_t p;
    rlp_cat_parser_init_list(&p, items, 2U, 1U);
    for (size_t i = 0; i < len; ++i) {
        assert(rlp_cat_parser_feed(&p, (const uint8_t *)(json + i), 1U) == RLP_CAT_PARSE_OK);
    }
    assert(rlp_cat_parser_finish(&p) == RLP_CAT_PARSE_OK);
    assert(p.total == 3U);
    assert(p.item_count == 2U);
    assert(strcmp(items[0].fid, "f2") == 0);
    assert(strcmp(items[0].name, "App \"Two\"") == 0);
    assert(strcmp(items[0].author, "Bob") == 0);
    assert(strcmp(items[1].fid, "f3") == 0);

    /* Feed split at every single boundary. */
    for (size_t sp = 0; sp <= len; ++sp) {
        rlp_cat_l_item_t out[4];
        rlp_cat_parser_init_list(&p, out, 4U, 0U);
        assert(rlp_cat_parser_feed(&p, (const uint8_t *)json, sp) == RLP_CAT_PARSE_OK);
        assert(rlp_cat_parser_feed(&p, (const uint8_t *)(json + sp), len - sp) == RLP_CAT_PARSE_OK);
        assert(rlp_cat_parser_finish(&p) == RLP_CAT_PARSE_OK);
        assert(p.total == 3U && p.item_count == 3U);
        assert(strcmp(out[0].name, "Tool One") == 0);
        assert(strcmp(out[1].name, "App \"Two\"") == 0);
        assert(strcmp(out[2].author, "Cat") == 0);
    }
}

static void test_versions_split_every_byte(void) {
    const char *json =
        "{\"versions\":["
        "{\"version\":\"v7.0.0\",\"file\":\"https:\\/\\/example.com\\/a.bin\","
        "\"published_at\":\"2026-12-07T01:02:03Z\",\"Fs\":1877376,\"ao\":65536,"
        "\"as\":1811840,\"s\":1,\"so\":2686976,\"ss\":1000,\"f\":1,\"fs\":200,\"f2\":1,\"fs2\":34},"
        "{\"version\":\"v6.0.0\",\"file\":\"http://insecure.example/b.bin\",\"Fs\":5000}"
        "]}";
    size_t len = strlen(json);

    for (size_t sp = 0; sp <= len; ++sp) {
        rlp_cat_l_version_t vers[4];
        rlp_cat_parser_t p;
        rlp_cat_parser_init_versions(&p, vers, 4U);
        assert(rlp_cat_parser_feed(&p, (const uint8_t *)json, sp) == RLP_CAT_PARSE_OK);
        assert(rlp_cat_parser_feed(&p, (const uint8_t *)(json + sp), len - sp) == RLP_CAT_PARSE_OK);
        assert(rlp_cat_parser_finish(&p) == RLP_CAT_PARSE_OK);
        assert(p.ver_count == 2U);
        assert(strcmp(vers[0].version, "v7.0.0") == 0);
        assert(strcmp(vers[0].date, "2026-12-07") == 0);
        assert(strcmp(vers[0].url, "https://example.com/a.bin") == 0);
        assert(vers[0].file_size == 1877376U);
        assert(vers[0].app_size == 1811840U);
        assert(vers[0].data_size == 1234U);
        assert(strcmp(vers[1].version, "v6.0.0") == 0);
        assert(vers[1].url[0] == '\0');
        assert(vers[1].app_size == 0U);
        assert(vers[1].data_size == 0U);
    }

    /* Byte-by-byte feed. */
    rlp_cat_l_version_t vers[2];
    rlp_cat_parser_t p;
    rlp_cat_parser_init_versions(&p, vers, 2U);
    for (size_t i = 0; i < len; ++i) {
        assert(rlp_cat_parser_feed(&p, (const uint8_t *)(json + i), 1U) == RLP_CAT_PARSE_OK);
    }
    assert(rlp_cat_parser_finish(&p) == RLP_CAT_PARSE_OK);
    assert(p.ver_count == 2U && vers[0].data_size == 1234U);
}

static void test_malformed_and_encode(void) {
    rlp_cat_l_item_t items[4];
    rlp_cat_parser_t p;

    const char *bad[] = {
        "{\"items\":[{\"fid\":\"a\"}",      /* unclosed */
        "{\"items\":[{\"fid\":\"\\x\"}]}",  /* bad escape */
        "{\"items\":[{\"fid\":\"\\u12\"}]}",/* short unicode escape */
        "{]",                               /* mismatched */
        "{\"items\":[{\"fid\":\"unterm",    /* unterminated string */
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        rlp_cat_parser_init_list(&p, items, 4U, 0U);
        rlp_cat_parse_err_t e1 = rlp_cat_parser_feed(&p, (const uint8_t *)bad[i], strlen(bad[i]));
        rlp_cat_parse_err_t e2 = (e1 == RLP_CAT_PARSE_OK) ? rlp_cat_parser_finish(&p) : e1;
        assert(e2 == RLP_CAT_PARSE_ERR);
    }

    char enc[32];
    assert(rlp_cat_url_encode("a b/c-1_2.3~4", enc, sizeof(enc)));
    assert(strcmp(enc, "a%20b%2Fc-1_2.3~4") == 0);
    assert(!rlp_cat_url_encode("    ", enc, 5U));
}

static void test_about_and_board(void) {
    assert(strstr(rlp_cat_about("CFW277d2ed1aff59c89fd5437fef8b91"), "Security test tools") != NULL);
    assert(rlp_cat_about("unknown") == NULL && rlp_cat_about(NULL) == NULL);
    assert(rlp_cat_board_of("https://x/Bruce-LAUNCHER_CYD-2432W328R-or-S024R.bin") == RLP_CAT_BOARD_THIS);
    assert(rlp_cat_board_of("https://x/cyd_2432S024_guition.bin") == RLP_CAT_BOARD_THIS);
    assert(rlp_cat_board_of("https://x/cyd_2432s024_GUITION.bin") == RLP_CAT_BOARD_THIS);
    assert(rlp_cat_board_of("https://x/unigeek-2432w328r.bin") == RLP_CAT_BOARD_THIS);
    assert(rlp_cat_board_of("https://x/unigeek-2432W328R.bin") == RLP_CAT_BOARD_THIS);
    assert(rlp_cat_board_of("https://x/Tactility-cyd-2432s028rv3.bin") == RLP_CAT_BOARD_OTHER);
    assert(rlp_cat_board_of("https://x/Launcher-CYD-2-USB.bin") == RLP_CAT_BOARD_OTHER);
    assert(rlp_cat_board_of("https://x/Some-CYD2USB-Matrix.bin") == RLP_CAT_BOARD_OTHER);
    assert(rlp_cat_board_of("https://x/s028/firmware.bin") == RLP_CAT_BOARD_UNKNOWN);
    assert(rlp_cat_board_of("") == RLP_CAT_BOARD_UNKNOWN && rlp_cat_board_of(NULL) == RLP_CAT_BOARD_UNKNOWN);
}

static void test_swap_and_fid_by_name(void) {
    assert(strcmp(rlp_cat_fid_by_name("Launcher"), "CFWdd6cd26c512de6416868fc09902de") == 0);
    assert(strcmp(rlp_cat_fid_by_name("Bruce"), "CFW277d2ed1aff59c89fd5437fef8b91") == 0);
    assert(strcmp(rlp_cat_fid_by_name("Tactility"), "CFWd7f13c8ad838918d9af1752fa8701") == 0);
    assert(strcmp(rlp_cat_fid_by_name("UniGeek"), "CFW162a50ca4a3bc7d0dce6e5ecd443b") == 0);
    assert(strcmp(rlp_cat_fid_by_name("Marauder"), "CFWc29574f616b9e6da58b7add4de19d") == 0);
    assert(rlp_cat_fid_by_name("bruce") == NULL);
    assert(rlp_cat_fid_by_name("") == NULL && rlp_cat_fid_by_name(NULL) == NULL);

    char url[128];

    /* Exact swaps for the 5 configured apps. */
    strcpy(url, "https://x/Launcher-2432S028.bin");
    assert(rlp_cat_swap_board("CFWdd6cd26c512de6416868fc09902de", url, sizeof(url)));
    assert(strcmp(url, "https://x/Launcher-2432S024R.bin") == 0);

    strcpy(url, "https://x/Bruce-2432S028.bin");
    assert(rlp_cat_swap_board("CFW277d2ed1aff59c89fd5437fef8b91", url, sizeof(url)));
    assert(strcmp(url, "https://x/Bruce-2432W328R-or-S024R.bin") == 0);

    strcpy(url, "https://x/Tactility-2432s028r.bin");
    assert(rlp_cat_swap_board("CFWd7f13c8ad838918d9af1752fa8701", url, sizeof(url)));
    assert(strcmp(url, "https://x/Tactility-2432s024r.bin") == 0);

    strcpy(url, "https://x/UniGeek-2432s028.bin");
    assert(rlp_cat_swap_board("CFW162a50ca4a3bc7d0dce6e5ecd443b", url, sizeof(url)));
    assert(strcmp(url, "https://x/UniGeek-2432w328r.bin") == 0);

    strcpy(url, "https://x/esp32_marauder_cyd_2432S028.bin");
    assert(rlp_cat_swap_board("CFWc29574f616b9e6da58b7add4de19d", url, sizeof(url)));
    assert(strcmp(url, "https://x/esp32_marauder_cyd_2432S024_guition.bin") == 0);

    /* Only first occurrence in last segment is replaced. */
    strcpy(url, "https://x/a-2432S028-2432S028.bin");
    assert(rlp_cat_swap_board("CFWdd6cd26c512de6416868fc09902de", url, sizeof(url)));
    assert(strcmp(url, "https://x/a-2432S024R-2432S028.bin") == 0);

    /* Case-sensitive: wrong case does not match. */
    strcpy(url, "https://x/Launcher-2432s028.bin");
    assert(!rlp_cat_swap_board("CFWdd6cd26c512de6416868fc09902de", url, sizeof(url)));
    assert(strcmp(url, "https://x/Launcher-2432s028.bin") == 0);

    /* Match only in an earlier path segment leaves url untouched. */
    strcpy(url, "https://x/2432S028/Launcher.bin");
    assert(!rlp_cat_swap_board("CFWdd6cd26c512de6416868fc09902de", url, sizeof(url)));
    assert(strcmp(url, "https://x/2432S028/Launcher.bin") == 0);

    /* No match leaves url untouched. */
    strcpy(url, "https://x/Launcher-generic.bin");
    assert(!rlp_cat_swap_board("CFWdd6cd26c512de6416868fc09902de", url, sizeof(url)));
    assert(strcmp(url, "https://x/Launcher-generic.bin") == 0);

    /* App without swap or unknown fid leaves url untouched. */
    strcpy(url, "https://x/App-2432S028.bin");
    assert(!rlp_cat_swap_board("CFW2ae67761b3538708d0604d1fa82a9", url, sizeof(url)));
    assert(!rlp_cat_swap_board("unknown", url, sizeof(url)));
    assert(!rlp_cat_swap_board(NULL, url, sizeof(url)));
    assert(!rlp_cat_swap_board("CFWdd6cd26c512de6416868fc09902de", NULL, sizeof(url)));
    assert(!rlp_cat_swap_board("CFWdd6cd26c512de6416868fc09902de", url, 0U));
    assert(strcmp(url, "https://x/App-2432S028.bin") == 0);

    /* Too small cap leaves url untouched; exact fit succeeds. */
    char small[40];
    strcpy(small, "https://x/Launcher-2432S028.bin");
    const size_t exact = strlen("https://x/Launcher-2432S024R.bin") + 1U;
    assert(!rlp_cat_swap_board("CFWdd6cd26c512de6416868fc09902de", small, exact - 1U));
    assert(strcmp(small, "https://x/Launcher-2432S028.bin") == 0);
    assert(rlp_cat_swap_board("CFWdd6cd26c512de6416868fc09902de", small, exact));
    assert(strcmp(small, "https://x/Launcher-2432S024R.bin") == 0);
}

static void test_is_newer(void) {
    assert(rlp_cat_is_newer("2026-01-01", "2026-01-02"));
    assert(rlp_cat_is_newer("2025-12-31", "2026-01-01"));
    assert(!rlp_cat_is_newer("2026-01-02", "2026-01-02"));
    assert(!rlp_cat_is_newer("2026-01-03", "2026-01-02"));
    assert(!rlp_cat_is_newer("", "2026-01-02"));
    assert(!rlp_cat_is_newer("2026-01-01", ""));
    assert(!rlp_cat_is_newer("2026/01/01", "2026-01-02"));
    assert(!rlp_cat_is_newer("2026-01-01", "2026-01-2"));
    assert(!rlp_cat_is_newer("2026-0a-01", "2026-01-02"));
    assert(!rlp_cat_is_newer(NULL, "2026-01-02"));
    assert(!rlp_cat_is_newer("2026-01-01", NULL));
}

static void test_picks_and_direct_url(void) {
    rlp_cat_l_item_t items[20];
    uint16_t total = 0U;
    size_t n = rlp_cat_picks(NULL, items, 0U, 20U, &total);
    assert(total == 8U && n == 8U);

    /* Entries with url first, then by name. */
    assert(strcmp(items[0].fid, "OScydguard") == 0);
    assert(strcmp(items[0].name, "CYD Guard") == 0);
    assert(strcmp(items[0].author, "netvader") == 0);
    assert(strcmp(items[1].fid, "OShangbc") == 0);
    assert(strcmp(items[1].name, "H@N Game Boy") == 0);
    assert(strcmp(items[1].author, "hackatnight") == 0);
    assert(strcmp(items[2].fid, "OSsquachwatch") == 0);
    assert(strcmp(items[2].name, "SquachWatch") == 0);
    assert(strcmp(items[2].author, "skizzophrenic") == 0);

    /* Entries with swap after, sorted by name. */
    assert(strcmp(items[3].name, "Bruce") == 0 && items[3].author[0] == '\0');
    assert(strcmp(items[4].name, "Launcher") == 0);
    assert(strcmp(items[5].name, "Marauder") == 0);
    assert(strcmp(items[6].name, "Tactility") == 0);
    assert(strcmp(items[7].name, "UniGeek") == 0);

    /* Paging */
    n = rlp_cat_picks("", items, 2U, 3U, &total);
    assert(total == 8U && n == 3U);
    assert(strcmp(items[0].name, "SquachWatch") == 0);
    assert(strcmp(items[1].name, "Bruce") == 0);
    assert(strcmp(items[2].name, "Launcher") == 0);
    n = rlp_cat_picks("", items, 8U, 5U, &total);
    assert(total == 8U && n == 0U);
    n = rlp_cat_picks("", NULL, 0U, 5U, &total);
    assert(total == 8U && n == 0U);

    /* Case-insensitive query on name and about, with whitespace trim. */
    n = rlp_cat_picks("  game boy ", items, 0U, 10U, &total);
    assert(total == 1U && n == 1U && strcmp(items[0].fid, "OShangbc") == 0);
    n = rlp_cat_picks("SMART GLASSES", items, 0U, 10U, &total);
    assert(total == 1U && n == 1U && strcmp(items[0].fid, "OSsquachwatch") == 0);
    n = rlp_cat_picks("bluetooth", items, 0U, 10U, &total);
    assert(total == 4U && n == 4U);
    n = rlp_cat_picks("no-such-app-xyz", items, 0U, 10U, &total);
    assert(total == 0U && n == 0U);
    n = rlp_cat_picks("   ", items, 0U, 20U, &total);
    assert(total == 8U && n == 8U);

    /* Direct URL lookup (binary search) and synthetic latest version. */
    const char *u = rlp_cat_direct_url("OSsquachwatch");
    assert(u != NULL && strstr(u, "rlphantom-r-firmware.bin") != NULL);
    assert(rlp_cat_direct_url("CFW277d2ed1aff59c89fd5437fef8b91") == NULL);
    assert(rlp_cat_direct_url("doesnotexist") == NULL);
    assert(rlp_cat_direct_url(NULL) == NULL);
    assert(strcmp(rlp_cat_project("OSsquachwatch"), "github.com/skizzophrenic/SquachWatch-CYD") == 0);
    assert(rlp_cat_project("CFW175d3533778f3a75c6a344b648193") == NULL); /* No page known */
    assert(rlp_cat_project("doesnotexist") == NULL && rlp_cat_project(NULL) == NULL);

    rlp_cat_l_version_t v;
    assert(rlp_cat_direct_version("OScydguard", &v));
    assert(strcmp(v.version, "latest") == 0);
    assert(v.date[0] == '\0');
    assert(strstr(v.url, "cyd-guard-firmware.bin") != NULL);
    assert(v.file_size == 0U && v.app_size == 0U && v.data_size == 0U);
    assert(!rlp_cat_direct_version("CFW277d2ed1aff59c89fd5437fef8b91", &v));
    assert(!rlp_cat_direct_version("OScydguard", NULL));
}

int main(void) {
    rlp_board_use(0, RLP_TOUCH_XPT_SHARED); /* ESP32-2432S024R */
    test_list_split_every_byte();
    test_versions_split_every_byte();
    test_malformed_and_encode();
    test_about_and_board();
    test_swap_and_fid_by_name();
    test_is_newer();
    test_picks_and_direct_url();
    printf("ALL APP CATALOG LOGIC TESTS PASSED!\n");
    return 0;
}
