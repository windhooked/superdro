#ifndef MOVER_H
#define MOVER_H

#include <stdint.h>
#include <stdbool.h>
#include "els_engine.h"   // stepper_axis_t

// Moves Z, X or both to an exact position in a straight line, and stops there.
//
// The axis with more steps leads and has the speed profile; the other one is derived
// from its steps, so the tool is on the line at every speed, also while speeding up,
// slowing down or after a hold. Speed can change at any time, for feeds that depend on
// the spindle.
typedef enum { MOVER_MOVING, MOVER_STOPPED, MOVER_DONE } mover_result_t;

typedef struct {
    stepper_axis_t lead, other;
    bool     forward[2];          // by axis
    int32_t  n, done;             // steps of the leading axis
    int32_t  m, err;              // steps of the other axis, and its share so far
    float    v, v_max, v_start;   // steps/s of the leading axis
    float    accel;               // steps/s^2
    uint8_t  dirs;                // 0: waiting to set the directions, 1: set, 2: settled
    uint32_t dir_us;
    uint32_t step_us, period_us;  // last time a step was waiting, and its period
} mover_t;

typedef struct { float rate[2], accel[2]; } mover_limits_t;   // by axis, in steps

// From standstill, dz and dx steps from here. Core 0.
void mover_start(mover_t *m, int32_t dz, int32_t dx, const mover_limits_t *limits);

// One pass of the control loop. `want` is the speed of the leading axis in steps/s (0: wait),
// `pos` counts the steps made, by axis. With `stop` the move slows down and rests where it
// is; calling again without it carries on. DONE and STOPPED are only returned at rest.
// Core 0 hot path. __not_in_flash_func.
mover_result_t mover_step(mover_t *m, int32_t pos[2], float want, bool stop);

#endif // MOVER_H
