#include "motion_detector.h"

#include <math.h>
#include <string.h>

static uint8_t score_for(float value)
{
    return (uint8_t)(fminf(100.0f, fmaxf(0.0f, value * 300.0f)) + 0.5f);
}

void md_start(motion_detector_t *d)
{
    memset(d, 0, sizeof(*d));
    d->state = MD_CALIBRATING;
}

void md_update(motion_detector_t *d, const float amplitudes[MD_BINS],
               uint32_t now_ms, uint8_t sensitivity)
{
    if (d->state == MD_IDLE || d->state == MD_NOISY) return;
    float mean = 0.0f;
    for (int i = 0; i < MD_BINS; ++i) mean += amplitudes[i];
    mean /= MD_BINS;
    if (mean < 1.0f) return;

    uint32_t dt = d->last_ms ? now_ms - d->last_ms : 40;
    d->last_ms = now_ms;
    if (dt > 250) {
        d->above_ms = d->below_ms = 0;
        d->filtered = 0.0f;
        if (d->state == MD_MOVING) d->state = MD_STILL;
        dt = 40;
    }
    float alpha = 1.0f - expf(-(float)dt / 120.0f);
    float normalized[MD_BINS];
    float error = 0.0f;
    for (int i = 0; i < MD_BINS; ++i) {
        normalized[i] = amplitudes[i] / mean;
        error += fabsf(normalized[i] - d->baseline[i]);
    }
    error /= MD_BINS;
    d->filtered += alpha * (error - d->filtered);

    if (d->state == MD_CALIBRATING) {
        ++d->frames;
        if (d->frames > 24) {
            ++d->noise_samples;
            float delta = d->filtered - d->noise_mean;
            d->noise_mean += delta / d->noise_samples;
            d->noise_m2 += delta * (d->filtered - d->noise_mean);
        }
        for (int i = 0; i < MD_BINS; ++i) {
            d->baseline[i] += (normalized[i] - d->baseline[i]) / d->frames;
        }
        if (d->frames >= MD_CAL_FRAMES) {
            float variance = d->noise_m2 / (d->noise_samples - 1);
            d->threshold = fmaxf(0.035f, d->noise_mean + 4.0f * sqrtf(fmaxf(0.0f, variance)) + 0.01f);
            d->state = d->threshold > 0.20f ? MD_NOISY : MD_STILL;
            d->filtered = 0.0f;
        }
        return;
    }

    float factor = 1.5f - 0.01f * sensitivity;
    float trigger = d->threshold * factor;
    d->score = score_for(d->filtered);
    d->threshold_score = score_for(trigger);
    if (d->state == MD_STILL) {
        d->above_ms = d->filtered >= trigger && error >= trigger ? d->above_ms + dt : 0;
        if (d->above_ms >= 160) {
            d->state = MD_MOVING;
            d->below_ms = 0;
        }
    } else if (d->state == MD_MOVING) {
        d->below_ms = d->filtered < trigger * 0.70f ? d->below_ms + dt : 0;
        if (d->below_ms >= 240) {
            d->state = MD_STILL;
            d->above_ms = 0;
        }
    }
    if (d->state == MD_STILL && d->filtered < trigger * 0.70f) {
        for (int i = 0; i < MD_BINS; ++i) {
            d->baseline[i] += 0.001f * (normalized[i] - d->baseline[i]);
        }
    }
}
