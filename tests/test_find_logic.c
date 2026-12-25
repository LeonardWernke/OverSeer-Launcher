/* Finding files in GitHub projects (firmware/core/github_manager/find_logic.c). */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "github_manager/find_logic.h"

static rlp_find_repo_t s_repos[3];
static rlp_find_file_t s_files[3];

static rlp_find_reader_t reader(void) {
    rlp_find_reader_t r;
    memset(&r, 0, sizeof(r));
    r.repo = "a/b";
    r.repos = s_repos;
    r.files = s_files;
    r.max = 3;
    return r;
}

/* In pieces of any size the answer must be the same */
static bool feed(rlp_find_reader_t *r, const char *t, size_t piece) {
    for (size_t at = 0, n = strlen(t); at < n; at += piece) {
        if (!rlp_find_feed(r, (const uint8_t *)t + at, n - at < piece ? n - at : piece)) return false;
    }
    return true;
}

static void repos(void) {
    static const char kJson[] =
        "{\"total_count\": 3,\"incomplete_results\":false,\"items\":[{\"id\":1,\"name\":\"no\",\"full_name\":\"own/one\","
        "\"owner\":{\"login\":\"own\",\"id\":7,\"full_name\":\"trap/trap\",\"stargazers_count\":9},\"description\":\"Say \\\"hi\\\" \\u00e9\\n{[x\","
        "\"stargazers_count\":1234,\"topics\":[\"a\",\"b\"],\"license\":null},"
        "{\"full_name\":\"own/two\",\"description\":null,\"stargazers_count\": 0 }]}";
    for (size_t piece = 1; piece < 60; ++piece) {
        rlp_find_reader_t r = reader();
        rlp_find_start(&r, RLP_FIND_READ_REPOS, RLP_FIND_ALL);
        assert(feed(&r, kJson, piece) && !r.more && !r.bad && r.count == 2);
        assert(strcmp(s_repos[0].name, "own/one") == 0 && s_repos[0].stars == 1234);
        assert(strcmp(s_repos[0].about, "Say \"hi\" ? {[x") == 0);
        assert(strcmp(s_repos[1].name, "own/two") == 0 && !s_repos[1].about[0] && s_repos[1].stars == 0);
    }
}

static void files(void) {
    static const char kRel[] =
        "[{\"tag_name\":\"v1.0\",\"name\":\"trap\",\"assets\":[{\"name\":\"app.bin\",\"uploader\":{\"name\":\"x.bin\",\"size\":1},\"size\":77},"
        "{\"name\":\"bootloader.bin\",\"size\":5}],\"body\":\"text\"},{\"tag_name\":\"v0\",\"assets\":[]}]";
    static const char kTree[] =
        "{\"sha\":\"0\",\"tree\":[{\"path\":\"docs\",\"type\":\"tree\"},{\"path\":\"docs/a page.html\",\"mode\":\"100644\",\"type\":\"blob\",\"size\":4241},"
        "{\"path\":\"src/main.c\",\"type\":\"blob\",\"size\":1},{\"path\":\"test/x.html\",\"type\":\"blob\",\"size\":1},"
        "{\"path\":\"dir.bin\",\"type\":\"tree\"},{\"path\":\"b.ir\",\"type\":\"blob\",\"size\":3},{\"path\":\"c.ir\",\"type\":\"blob\",\"size\":3}],\"truncated\":false}";
    for (size_t piece = 1; piece < 60; ++piece) {
        rlp_find_reader_t r = reader();
        rlp_find_start(&r, RLP_FIND_READ_RELEASES, RLP_FIND_ALL);
        assert(feed(&r, kRel, piece) && r.count == 1);
        assert(strcmp(s_files[0].path, "v1.0/app.bin") == 0 && s_files[0].size == 77 && s_files[0].release);
        rlp_find_start(&r, RLP_FIND_READ_TREE, RLP_FIND_ALL); /* Goes on in the same list */
        assert(!feed(&r, kTree, piece) && r.more && !r.bad && r.count == 3);
        assert(strcmp(s_files[1].path, "docs/a page.html") == 0 && s_files[1].size == 4241 && !s_files[1].release);
        assert(strcmp(s_files[2].path, "b.ir") == 0);
        /* The next page of the list */
        r = reader();
        r.skip = 3;
        rlp_find_start(&r, RLP_FIND_READ_RELEASES, RLP_FIND_ALL);
        assert(feed(&r, kRel, piece) && r.count == 0);
        rlp_find_start(&r, RLP_FIND_READ_TREE, RLP_FIND_ALL);
        assert(feed(&r, kTree, piece) && !r.more && r.count == 1 && strcmp(s_files[0].path, "c.ir") == 0);
        r = reader();
        rlp_find_start(&r, RLP_FIND_READ_TREE, RLP_FIND_PAGE);
        assert(feed(&r, kTree, piece) && r.count == 1);
    }
}

static void broken(void) {
    static const char *const k_bad[] = { "<html>", "{]", "}", "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[" };
    for (size_t i = 0; i < sizeof(k_bad) / sizeof(k_bad[0]); ++i) {
        rlp_find_reader_t r = reader();
        rlp_find_start(&r, RLP_FIND_READ_TREE, RLP_FIND_ALL);
        assert(!feed(&r, k_bad[i], 3) && r.bad);
        assert(!rlp_find_feed(&r, (const uint8_t *)" ", 1));
    }
    /* Names of any length and any bytes: no write past the end (sanitizer), nothing cut off is taken */
    static char big[4000];
    unsigned seed = 1;
    for (int round = 0; round < 3000; ++round) {
        size_t n = (size_t)snprintf(big, sizeof(big), "{\"tree\":[{\"type\":\"blob\",\"path\":\"");
        const size_t len = (size_t)(round % 300);
        for (size_t i = 0; i < len; ++i) {
            seed = seed * 1103515245U + 12345U;
            const char c = (char)(seed >> 16);
            big[n++] = c == '"' || c == '\\' || c == 0 ? 'x' : c;
        }
        n += (size_t)snprintf(big + n, sizeof(big) - n, ".html\"}]}");
        rlp_find_reader_t r = reader();
        rlp_find_start(&r, RLP_FIND_READ_TREE, RLP_FIND_ALL);
        rlp_find_feed(&r, (const uint8_t *)big, n);
        assert(r.count == 0 || len + 5U < sizeof(s_files[0].path));
    }
}

static void project(const char *typed, const char *want) {
    char out[80];
    const bool ok = rlp_find_is_project(typed, out, sizeof(out));
    if (ok != (want != NULL) || (ok && strcmp(out, want) != 0)) {
        printf("%s\n", typed);
        assert(false);
    }
}

static void addresses(void) {
    project("a-b/c.d", "a-b/c.d");
    project(" https://github.com/a/b.git ", "a/b");
    project("HTTPS://www.GitHub.com/a/b/tree/main/x y", "a/b");
    project("github.com/a/b?tab=1", "a/b");
    project("tv remote", NULL);
    project("ir/tv remote", NULL);
    project("a", NULL);
    project("a/", NULL);
    project("/a", NULL);
    project("a/..", NULL);
    project("../a", NULL);
    project("https://example.com/a/b", NULL);
    project("https://gitlab.com/a/b", NULL);
    project("https://github.com/a", NULL);

    char url[RLP_FIND_URL];
    assert(rlp_find_search_url("tv & r\xc3\xa4", RLP_FIND_RADIO, 2, url, sizeof(url)));
    assert(strcmp(url, "https://api.github.com/search/repositories?per_page=12&page=2&q=tv%20%26%20r%C3%A4%20flipper") == 0);
    assert(!rlp_find_search_url("0123456789", RLP_FIND_ALL, 1, url, 70));
    rlp_find_file_t f = { .path = "v1+2/a b.bin", .release = true };
    assert(rlp_find_file_url("a/b", &f, url, sizeof(url)));
    assert(strcmp(url, "https://github.com/a/b/releases/download/v1%2B2/a%20b.bin") == 0);
    f.release = false;
    assert(rlp_find_file_url("a/b", &f, url, sizeof(url)));
    assert(strcmp(url, "https://raw.githubusercontent.com/a/b/HEAD/v1%2B2/a%20b.bin") == 0);

    char name[81];
    assert(rlp_find_card_name("x/y/a:b.html", name, sizeof(name)) && strcmp(name, "a_b.html") == 0);
    assert(rlp_find_card_name("https://x.example/f/page.html?v=1.2#a", name, sizeof(name)) && strcmp(name, "page.html") == 0);
    assert(!rlp_find_card_name("x/noend", name, sizeof(name)));
    for (int k = 0; k < RLP_FIND_KINDS; ++k) assert(rlp_find_kind_name((rlp_find_kind_t)k)[0]);
}

int main(void) {
    repos();
    files();
    broken();
    addresses();
    puts("ALL FIND LOGIC TESTS PASSED!");
    return 0;
}
