#include "../main/motion_detector.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static void frame(float *values, int index, float movement, float gain)
{
    for (int i = 0; i < MD_BINS; ++i) {
        float shape = 1.0f + 0.25f * sinf(i * 0.37f);
        float noise = 0.005f * sinf(index * 0.7f + i * 0.9f);
        float change = movement * ((i % 2) ? 1.0f : -1.0f);
        values[i] = gain * (shape + noise + change);
    }
}

int main(void)
{
    motion_detector_t d;
    float values[MD_BINS];
    uint32_t now = 1000;
    md_start(&d);
    for (int i = 0; i < MD_CAL_FRAMES; ++i, now += 40) {
        frame(values, i, 0.0f, 1.0f);
        md_update(&d, values, now, 48);
    }
    assert(d.state == MD_STILL);
    for (int i = 0; i < 200; ++i, now += 40) {
        frame(values, i, 0.0f, i % 2 ? 0.6f : 1.4f);
        md_update(&d, values, now, 48);
        assert(d.state == MD_STILL);
    }
    for (int i = 0; i < 30; ++i, now += 40) {
        frame(values, i, 0.30f, 1.0f);
        md_update(&d, values, now, 48);
    }
    assert(d.state == MD_MOVING);
    for (int i = 0; i < 40; ++i, now += 40) {
        frame(values, i, 0.0f, 1.0f);
        md_update(&d, values, now, 48);
    }
    assert(d.state == MD_STILL);
    for (int i = 0; i < 3; ++i, now += 40) {
        frame(values, i, 0.30f, 1.0f);
        md_update(&d, values, now, 48);
    }
    assert(d.state == MD_STILL);
    md_start(&d);
    for (int i = 0; i < MD_CAL_FRAMES; ++i, now += 40) {
        frame(values, i, (i / 6) % 2 ? 0.8f : -0.8f, 1.0f);
        md_update(&d, values, now, 48);
    }
    assert(d.state == MD_NOISY);
    puts("Motion detector synthetic tests passed");
    return 0;
}
