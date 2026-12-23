#include "boot/eye_render.h"

/* Eye shape in pixels at scale 1.0. Characters are 8x8. */
#define EYE_HW       112
#define EYE_HH       50
#define EYE_IRIS_R   42
#define EYE_PUPIL_R  15
#define EYE_GLINT_X  (-12)
#define EYE_GLINT_Y  (-12)

static inline int32_t iabs32(int32_t v) { return v < 0 ? -v : v; }

char rlp_eye_char(int x, int y, const rlp_eye_pose_t *pose, rlp_eye_tone_t *tone) {
    *tone = RLP_EYE_TONE_LID;
    int32_t scale = pose->scale_q8 > 0U ? (int32_t)pose->scale_q8 : 256;
    int32_t hw = (EYE_HW * scale) >> 8;
    int32_t hh = (((EYE_HH * scale) >> 8) * (int32_t)pose->open) / 255;
    int32_t ax = iabs32(x);
    if (ax >= hw) return ' ';
    if (ax >= hw - 8 && iabs32(y) < 4) return x < 0 ? '<' : '>';

    /* The lids are two parabolas. d is the distance inside the nearer one. */
    int32_t lid = hh - (int32_t)(((int64_t)hh * x * x) / ((int64_t)hw * hw));
    int32_t d = lid - iabs32(y);
    if (d < -4) return ' ';
    if (d < 4) {
        int32_t slope_pct = (int32_t)(((int64_t)200 * hh * ax) / ((int64_t)hw * hw));
        if (slope_pct < 45) return '=';
        return ((x < 0) == (y < 0)) ? '/' : '\\';
    }

    int32_t rx = x - ((pose->gaze_x * scale) >> 8);
    int32_t ry = y - ((pose->gaze_y * scale) >> 8);
    int32_t r_iris = (EYE_IRIS_R * scale) >> 8;
    int32_t r_pupil = (EYE_PUPIL_R * scale) >> 8;
    int64_t r2 = (int64_t)rx * rx + (int64_t)ry * ry;

    if (scale < 1024 && iabs32(rx - ((EYE_GLINT_X * scale) >> 8)) <= 4 &&
        iabs32(ry - ((EYE_GLINT_Y * scale) >> 8)) <= 4) {
        *tone = RLP_EYE_TONE_GLINT;
        return 'O';
    }
    if (r2 < (int64_t)r_pupil * r_pupil) return ' ';
    if (r2 < (int64_t)r_iris * r_iris) {
        static const char k_ring[] = "@@##%%**";
        int32_t q = (int32_t)((r2 * 8) / ((int64_t)r_iris * r_iris));
        *tone = q >= 6 ? RLP_EYE_TONE_IRIS_DARK : RLP_EYE_TONE_IRIS;
        return k_ring[q];
    }
    *tone = RLP_EYE_TONE_WHITE;
    return d < 12 ? ':' : '.';
}

/* Smoothstep on u in 0..1024 -> 0..1024. */
static int32_t ease_in_out(int32_t u) {
    if (u <= 0) return 0;
    if (u >= 1024) return 1024;
    return (int32_t)(((int64_t)u * u * (3072 - 2 * u)) >> 20);
}

static int32_t ease_out_quad(int32_t u) {
    if (u <= 0) return 0;
    if (u >= 1024) return 1024;
    int32_t inv = 1024 - u;
    return 1024 - (int32_t)(((int64_t)inv * inv) >> 10);
}

static int32_t ease_in_cubic(int32_t u) {
    if (u <= 0) return 0;
    if (u >= 1024) return 1024;
    return (int32_t)((((int64_t)u * u) >> 10) * u >> 10);
}

static int32_t lerp_i32(int32_t a, int32_t b, int32_t t1024) {
    return a + (int32_t)(((int64_t)(b - a) * t1024) >> 10);
}

static int32_t seg_u(uint32_t t, uint32_t t0, uint32_t t1) {
    if (t <= t0) return 0;
    if (t >= t1) return 1024;
    return (int32_t)(((uint64_t)(t - t0) * 1024U) / (t1 - t0));
}

bool rlp_eye_timeline(uint32_t t_ms, rlp_eye_pose_t *out) {
    const uint16_t k_zoom_end_q8 = 3600U;
    rlp_eye_pose_t p = { 0, 0, 255U, 256U };
    bool alive = true;

    if (t_ms < 380U) {
        /* Open smoothly from closed. */
        int32_t e = ease_out_quad(seg_u(t_ms, 0U, 380U));
        p.open = (uint8_t)lerp_i32(0, 255, e);
    } else if (t_ms < 520U) {
        /* Hold center. */
    } else if (t_ms < 620U) {
        /* Saccade left. */
        int32_t e = ease_in_out(seg_u(t_ms, 520U, 620U));
        p.gaze_x = (int16_t)lerp_i32(0, -38, e);
    } else if (t_ms < 820U) {
        p.gaze_x = -38;
    } else if (t_ms < 920U) {
        /* Saccade right. */
        int32_t e = ease_in_out(seg_u(t_ms, 820U, 920U));
        p.gaze_x = (int16_t)lerp_i32(-38, 38, e);
        p.gaze_y = (int16_t)lerp_i32(0, -2, e);
    } else if (t_ms < 1120U) {
        p.gaze_x = 38;
        p.gaze_y = -2;
    } else if (t_ms < 1220U) {
        /* Saccade up-left. */
        int32_t e = ease_in_out(seg_u(t_ms, 1120U, 1220U));
        p.gaze_x = (int16_t)lerp_i32(38, -28, e);
        p.gaze_y = (int16_t)lerp_i32(-2, -14, e);
    } else if (t_ms < 1420U) {
        p.gaze_x = -28;
        p.gaze_y = -14;
    } else if (t_ms < 1530U) {
        /* Quick blink close while shifting toward down-right. */
        int32_t e = ease_in_out(seg_u(t_ms, 1420U, 1530U));
        p.open = (uint8_t)lerp_i32(255, 0, e);
        p.gaze_x = (int16_t)lerp_i32(-28, 26, e);
        p.gaze_y = (int16_t)lerp_i32(-14, 12, e);
    } else if (t_ms < 1650U) {
        /* Blink open looking down-right. */
        int32_t e = ease_out_quad(seg_u(t_ms, 1530U, 1650U));
        p.open = (uint8_t)lerp_i32(0, 255, e);
        p.gaze_x = 26;
        p.gaze_y = 12;
    } else if (t_ms < 1850U) {
        p.gaze_x = 26;
        p.gaze_y = 12;
    } else if (t_ms < 1970U) {
        /* Snap back to center. */
        int32_t e = ease_in_out(seg_u(t_ms, 1850U, 1970U));
        p.gaze_x = (int16_t)lerp_i32(26, 0, e);
        p.gaze_y = (int16_t)lerp_i32(12, 0, e);
    } else if (t_ms < RLP_EYE_ZOOM_START_MS) {
        /* Brief center hold before zoom. */
    } else if (t_ms < RLP_EYE_DURATION_MS) {
        /* Accelerating pan-in until pupil fills the screen. */
        int32_t e = ease_in_cubic(seg_u(t_ms, RLP_EYE_ZOOM_START_MS, RLP_EYE_DURATION_MS));
        p.scale_q8 = (uint16_t)lerp_i32(256, k_zoom_end_q8, e);
    } else {
        p.gaze_x = 0;
        p.gaze_y = 0;
        p.open = 255U;
        p.scale_q8 = k_zoom_end_q8;
        alive = false;
    }

    if (out) *out = p;
    return alive;
}

#define IDLE_LOOK_MS  2600U
#define IDLE_MOVE_MS  160U
#define IDLE_BLINK_MS 260U

static void idle_target(uint32_t k, int32_t *x, int32_t *y) {
    uint32_t h = (k + 1U) * 2654435761U;
    h ^= h >> 15;
    *x = k % 4U == 0U ? 0 : (int32_t)(h % 77U) - 38;
    *y = k % 4U == 0U ? 0 : (int32_t)((h >> 8) % 27U) - 13;
}

void rlp_eye_idle(uint32_t t_ms, rlp_eye_pose_t *out) {
    const uint32_t k = t_ms / IDLE_LOOK_MS, t = t_ms % IDLE_LOOK_MS;
    int32_t x0, y0, x1, y1;
    idle_target(k == 0U ? 0U : k - 1U, &x0, &y0);
    idle_target(k, &x1, &y1);
    const int32_t e = ease_in_out(seg_u(t, 0U, IDLE_MOVE_MS));
    out->gaze_x = (int16_t)lerp_i32(x0, x1, e);
    out->gaze_y = (int16_t)lerp_i32(y0, y1, e);
    out->scale_q8 = 256U;
    out->open = 255U;
    if (k % 2U == 1U && t >= IDLE_LOOK_MS - IDLE_BLINK_MS) {
        const uint32_t b = t - (IDLE_LOOK_MS - IDLE_BLINK_MS), half = IDLE_BLINK_MS / 2U;
        out->open = (uint8_t)(b < half ? 255U - b * 255U / half : (b - half) * 255U / half);
    }
}
