#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>

#include "boot/eye_render.h"

#define COLS 40
#define ROWS 30

static void test_timeline(void) {
    assert(RLP_EYE_DURATION_MS >= 2600U && RLP_EYE_DURATION_MS <= 3200U);

    rlp_eye_pose_t p;
    bool saw_open_zero = false;
    bool saw_open_full = false;
    bool saw_left = false;
    bool saw_right = false;
    bool saw_blink_close = false;

    for (uint32_t t = 0; t < RLP_EYE_DURATION_MS; t += 10U) {
        bool alive = rlp_eye_timeline(t, &p);
        assert(alive == true);
        assert(p.gaze_x >= -60 && p.gaze_x <= 60);
        assert(p.gaze_y >= -40 && p.gaze_y <= 40);
        assert(p.scale_q8 >= 256U);
        if (t == 0U && p.open == 0U) saw_open_zero = true;
        if (p.open == 255U) saw_open_full = true;
        if (p.gaze_x < -20) saw_left = true;
        if (p.gaze_x > 20) saw_right = true;
        if (t >= 1450U && t <= 1560U && p.open < 40U) saw_blink_close = true;
    }

    assert(saw_open_zero && saw_open_full && saw_left && saw_right && saw_blink_close);

    /* At and past duration: returns false, centered, open, zoomed. */
    assert(rlp_eye_timeline(RLP_EYE_DURATION_MS, &p) == false);
    assert(p.gaze_x == 0 && p.gaze_y == 0);
    assert(p.open == 255U);
    assert(p.scale_q8 >= 3100U);

    assert(rlp_eye_timeline(RLP_EYE_DURATION_MS + 500U, &p) == false);
    assert(p.gaze_x == 0 && p.gaze_y == 0);

    printf("  PASS test_timeline\n");
}

static char at(int col, int row, const rlp_eye_pose_t *p, rlp_eye_tone_t *tone) {
    char c = rlp_eye_char(col * 8 + 4 - COLS * 4, row * 8 + 4 - ROWS * 4, p, tone);
    assert(c >= 0x20 && c < 0x7F);
    assert((unsigned)*tone < RLP_EYE_TONE_COUNT);
    return c;
}

static void test_closed_eye(void) {
    rlp_eye_pose_t closed = { 0, 0, 0U, 256U };
    rlp_eye_tone_t tone;
    int drawn = 0;
    for (int r = 0; r < ROWS; ++r) {
        for (int c = 0; c < COLS; ++c) {
            if (at(c, r, &closed, &tone) == ' ') continue;
            ++drawn;
            assert(tone == RLP_EYE_TONE_LID);
        }
    }
    assert(drawn > 0);
    printf("  PASS test_closed_eye\n");
}

static void test_open_eye(void) {
    rlp_eye_pose_t open_pose = { 0, 0, 255U, 256U };
    rlp_eye_tone_t tone;
    int seen[RLP_EYE_TONE_COUNT] = { 0 };
    for (int c = 0; c < COLS; ++c) {
        bool lid = false;
        for (int r = 0; r < ROWS; ++r) {
            if (at(c, r, &open_pose, &tone) == ' ') continue;
            ++seen[tone];
            if (tone == RLP_EYE_TONE_LID) lid = true;
        }
        /* The outline has no gaps between its corners. */
        assert(lid == (c >= 6 && c < COLS - 6));
    }
    for (int i = 0; i < RLP_EYE_TONE_COUNT; ++i) assert(seen[i] > 0);
    assert(at(0, 0, &open_pose, &tone) == ' ');
    assert(rlp_eye_char(0, 0, &open_pose, &tone) == ' '); /* Pupil */
    printf("  PASS test_open_eye\n");
}

static void test_last_frame_is_blank(void) {
    rlp_eye_pose_t last;
    rlp_eye_tone_t tone;
    assert(rlp_eye_timeline(RLP_EYE_DURATION_MS, &last) == false);
    for (int r = 0; r < ROWS; ++r) {
        for (int c = 0; c < COLS; ++c) assert(at(c, r, &last, &tone) == ' ');
    }
    printf("  PASS test_last_frame_is_blank\n");
}

static void test_idle(void) {
    unsigned blinks = 0, looks = 0;
    rlp_eye_pose_t last, p;
    rlp_eye_idle(0U, &last);
    for (uint32_t t = 0; t < 120000U; t += 10U) {
        rlp_eye_idle(t, &p);
        assert(p.gaze_x >= -38 && p.gaze_x <= 38 && p.gaze_y >= -14 && p.gaze_y <= 13 && p.scale_q8 == 256U);
        if (p.open < 40U && last.open >= 40U) blinks++;
        if (p.gaze_x != last.gaze_x) looks++;
        assert(p.gaze_x - last.gaze_x < 30 && last.gaze_x - p.gaze_x < 30); /* No jumps */
        last = p;
    }
    assert(blinks >= 15U && blinks <= 30U && looks > 100U);
    printf("  PASS test_idle\n");
}

/* "--show" prints a few frames for a quick look. */
static void show(void) {
    static const uint32_t k_t[] = { 100U, 450U, 700U, 1000U, 1300U, 1530U, 1750U, 2500U, 2700U };
    for (size_t i = 0; i < sizeof(k_t) / sizeof(k_t[0]); ++i) {
        rlp_eye_pose_t p;
        rlp_eye_tone_t tone;
        rlp_eye_timeline(k_t[i], &p);
        printf("t=%u ms\n", (unsigned)k_t[i]);
        for (int r = 7; r < 23; ++r) {
            for (int c = 0; c < COLS; ++c) putchar(at(c, r, &p, &tone));
            putchar('\n');
        }
    }
}

int main(int argc, char **argv) {
    (void)argv;
    if (argc > 1) { show(); return 0; }
    printf("=== ASCII Eye Unit Tests ===\n");
    test_timeline();
    test_closed_eye();
    test_open_eye();
    test_last_frame_is_blank();
    test_idle();
    printf("ALL EYE RENDERER TESTS PASSED!\n");
    return 0;
}
