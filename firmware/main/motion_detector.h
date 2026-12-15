#pragma once

#include <stdint.h>

#define MD_BINS 62
#define MD_CAL_FRAMES 72

typedef enum {
    MD_IDLE = 0,
    MD_CALIBRATING = 1,
    MD_STILL = 2,
    MD_MOVING = 3,
    MD_NOISY = 4,
    MD_NO_DATA = 5
} motion_state_t;

typedef struct {
    float baseline[MD_BINS];
    float filtered;
    float noise_mean;
    float noise_m2;
    float threshold;
    uint32_t last_ms;
    uint32_t above_ms;
    uint32_t below_ms;
    uint16_t frames;
    uint16_t noise_samples;
    uint8_t score;
    uint8_t threshold_score;
    motion_state_t state;
} motion_detector_t;

void md_start(motion_detector_t *detector);
void md_update(motion_detector_t *detector, const float amplitudes[MD_BINS],
               uint32_t now_ms, uint8_t sensitivity);
