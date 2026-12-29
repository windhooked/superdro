#include "follow.h"
#include <math.h>
#include "pico/stdlib.h"

#define SYS_HZ     125000000.0f

// Each step of lag adds this share of the spindle speed, so that small corrections
// stay well inside the 10% allowed variation between steps
#define GAIN       (1.0f / 16.0f)
#define SMOOTHING  (1.0f / 8.0f)    // per step

bool follow_init(follow_t *f, float v_max, float accel) {
    if (!(v_max > 0.0f) || !(accel > 0.0f)) return false;
    f->accel   = accel;
    f->v_max   = v_max;
    f->v_start = sqrtf(2.0f * accel);
    if (f->v_start > v_max) f->v_start = v_max;
    follow_start(f);
    return true;
}

void __not_in_flash_func(follow_start)(follow_t *f) {
    f->v      = 0.0f;
    f->v_ref  = 0.0f;
    f->synced = false;
}

uint32_t __not_in_flash_func(follow_next)(follow_t *f, float v_spindle, int32_t lag) {
    if (f->v_ref <= 0.0f) f->v_ref = v_spindle;
    else f->v_ref += (v_spindle - f->v_ref) * SMOOTHING;
    v_spindle = f->v_ref;

    float want = v_spindle;
    if (lag > 0) {
        // Fastest approach from which half the acceleration can still slow the axis
        // down in time, and gentler than that for the last few steps
        float brake  = sqrtf(f->accel * (float)lag);
        float gentle = v_spindle * GAIN * (float)lag;
        want += brake < gentle ? brake : gentle;
    } else if (f->v > want) {
        f->v = want;         // nothing owed: the axis waits for the spindle anyway
    }
    // Below v_start steps are simply made as they fall due
    if (want < f->v_start) want = f->v_start;
    if (want > f->v_max)   want = f->v_max;

    // v^2 can change by 2a per step
    float v2 = f->v * f->v;
    float da = 2.0f * f->accel;
    float next = want;
    if (want > f->v) {
        float up = sqrtf(v2 + da);
        if (next > up) next = up;
    } else if (v2 > da) {
        float down = sqrtf(v2 - da);
        if (next < down) next = down;
    }
    f->v = next;
    if (lag <= 1 && next >= 0.97f * v_spindle) f->synced = true;
    return (uint32_t)(SYS_HZ / next);
}

void __not_in_flash_func(follow_brake)(follow_t *f, uint32_t us_since_step) {
    if (f->v * (float)us_since_step > 1e6f) f->v = 1e6f / (float)us_since_step;
}

uint32_t __not_in_flash_func(follow_slow_down)(follow_t *f) {
    float v2 = f->v * f->v - 2.0f * f->accel;
    if (v2 < f->v_start * f->v_start) {     // the speed it could also start from
        follow_start(f);
        return 0;
    }
    f->v = sqrtf(v2);
    return (uint32_t)(SYS_HZ / f->v);
}

int32_t __not_in_flash_func(follow_allowed_lag)(const follow_t *f, float v_spindle) {
    if (f->synced) return 0;
    // v^2 / 2a is owed when the axis first reaches the spindle speed. Allow twice
    // that, since the measured speed can be off
    if (f->v_ref > v_spindle) v_spindle = f->v_ref;
    return (int32_t)(v_spindle * v_spindle / f->accel) + 1;
}
