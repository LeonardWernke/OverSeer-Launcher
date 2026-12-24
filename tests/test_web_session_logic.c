#include <assert.h>
#include <stdio.h>

#include "web_ui/web_session_logic.h"

int main(void) {
    const int64_t s = 1000000LL;
    /* Also after 50 days, when a 32 bit millisecond counter has started again */
    const int64_t starts[] = { 0, 5 * s, 2146 * s, 4294 * s, 50LL * 86400 * s };
    for (unsigned i = 0; i < sizeof(starts) / sizeof(starts[0]); ++i) {
        const int64_t end = rlp_session_end(starts[i]);
        assert(end - starts[i] == 1800 * s);
        assert(!rlp_session_over(starts[i], end));
        assert(!rlp_session_over(starts[i] + 1799 * s, end));
        assert(!rlp_session_over(end - 1, end));
        assert(rlp_session_over(end, end));
        assert(rlp_session_over(end + s, end));
    }
    /* Each request makes it longer, but never past 8 hours */
    assert(rlp_session_extend(100 * s, 5 * s) == 1900 * s);
    assert(rlp_session_extend(5 * s + 28800 * s - 60 * s, 5 * s) == 28805 * s);
    assert(rlp_session_over(28805 * s, rlp_session_extend(28804 * s, 5 * s)));
    printf("ALL WEB SESSION TESTS PASSED!\n");
    return 0;
}
