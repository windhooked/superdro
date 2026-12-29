#ifndef FOLLOW_H
#define FOLLOW_H

#include <stdint.h>
#include <stdbool.h>

// Speed control for an axis slaved to the spindle.
//
// The spindle is already turning when the axis engages, so the axis starts late: it
// accelerates past the spindle's speed, catches up the steps it owes, then settles
// at the spindle's speed. From then on it is in step ("synced"). The distance this
// takes is the run-in, about 2.5 to 3 x speed^2 / acceleration.
//
// This decides only how fast steps are made. Which steps are due is decided by the
// engine alone, so nothing here can affect the position in the thread.
typedef struct {
    float accel;      // steps/s^2
    float v_max;      // steps/s
    float v_start;    // speed that can be reached in one step from standstill
    float v;          // speed of the last queued step
    float v_ref;      // spindle speed, smoothed: the measurement is noisy
    bool  synced;     // caught up with the spindle since follow_start()
} follow_t;

// Limits in steps/s and steps/s^2. Returns false if either is not positive.
bool follow_init(follow_t *f, float v_max, float accel);

// The axis is at a standstill and has to catch up from here. Core 0.
void follow_start(follow_t *f);

// Period in clock cycles for the next step. v_spindle is the speed at which steps
// fall due; lag is how many other steps are due but not made yet.
// Core 0 hot path. __not_in_flash_func.
uint32_t follow_next(follow_t *f, float v_spindle, int32_t lag);

// Before slowing down to a stop. The axis may have been waiting for a slow or stopped
// spindle, so its speed is no more than one step in the time since the last one. Core 0.
void follow_brake(follow_t *f, uint32_t us_since_step);

// Period in clock cycles for the next step while slowing down, or 0 once the axis is slow
// enough to stop. Core 0 hot path. __not_in_flash_func.
uint32_t follow_slow_down(follow_t *f);

// Steps the axis may rightfully owe at this spindle speed: 0 once synced.
// Core 0 hot path. __not_in_flash_func.
int32_t follow_allowed_lag(const follow_t *f, float v_spindle);

// True if the axis cannot run faster than this and so could never catch up.
static inline bool follow_too_fast(const follow_t *f, float v_spindle) {
    return v_spindle > 0.95f * f->v_max;
}

#endif // FOLLOW_H
