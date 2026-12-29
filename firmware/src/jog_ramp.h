#ifndef JOG_RAMP_H
#define JOG_RAMP_H

#include <stdint.h>
#include <stdbool.h>

// Constant-acceleration speed profile for spindle-independent moves.
// Call jog_ramp_next() once per step that is actually queued.

typedef enum {
    JOG_RAMP_IDLE = 0,
    JOG_RAMP_ACCEL,
    JOG_RAMP_CRUISE,
    JOG_RAMP_DECEL,
} jog_ramp_phase_t;

typedef struct {
    jog_ramp_phase_t phase;
    bool     started;         // first step has been issued
    uint32_t n;               // steps needed to stop from the current speed
    uint32_t period_q8;       // current step period, clock cycles << 8
    uint32_t min_period_q8;   // step period at full speed
} jog_ramp_t;

// Start from standstill. Rates in steps/s and steps/s^2.
// Returns false (and stays idle) if either is not positive.
bool jog_ramp_start(jog_ramp_t *r, float max_rate, float accel);

// Begin decelerating to a stop. No effect when idle or already stopping.
void jog_ramp_stop(jog_ramp_t *r);

// Period of the next step in clock cycles, or 0 when the move is finished.
uint32_t jog_ramp_next(jog_ramp_t *r);

static inline bool jog_ramp_stopping(const jog_ramp_t *r) {
    return r->phase == JOG_RAMP_DECEL || r->phase == JOG_RAMP_IDLE;
}

#endif // JOG_RAMP_H
