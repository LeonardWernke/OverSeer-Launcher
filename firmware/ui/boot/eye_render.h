#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RLP_EYE_DURATION_MS 2900U
#define RLP_EYE_ZOOM_START_MS 2220U

typedef struct {
    int16_t  gaze_x;   /* px at scale 1.0 */
    int16_t  gaze_y;   /* px at scale 1.0 */
    uint8_t  open;     /* 0 closed .. 255 open */
    uint16_t scale_q8; /* 256 = 1.0 */
} rlp_eye_pose_t;

typedef enum {
    RLP_EYE_TONE_LID = 0,
    RLP_EYE_TONE_WHITE,
    RLP_EYE_TONE_IRIS_DARK,
    RLP_EYE_TONE_IRIS,
    RLP_EYE_TONE_GLINT,
    RLP_EYE_TONE_COUNT
} rlp_eye_tone_t;

/**
 * Character of the ASCII eye for the 8x8 cell whose centre is (x, y) pixels
 * from the eye centre. The pupil is blank, so the zoom ends on the background.
 */
char rlp_eye_char(int x, int y, const rlp_eye_pose_t *pose, rlp_eye_tone_t *tone);

/**
 * Evaluate the boot eye animation timeline at t_ms.
 * Writes the pose into *out (when non-NULL) and returns false once finished.
 */
bool rlp_eye_timeline(uint32_t t_ms, rlp_eye_pose_t *out);

/** Endless pose for the idle screen: looks around and blinks now and then. */
void rlp_eye_idle(uint32_t t_ms, rlp_eye_pose_t *out);

#ifdef __cplusplus
}
#endif
