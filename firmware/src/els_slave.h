#ifndef ELS_SLAVE_H
#define ELS_SLAVE_H

// What els.c and the turning cycles (cycle.c) use of the state machine in els_fsm.c, mostly
// Z following the spindle in a thread. Core 0 only, except els_axis_limits() and
// els_thread_ratio().

#include <stdint.h>
#include <stdbool.h>
#include "els_fsm.h"
#include "mover.h"

// Speed and acceleration limits in steps. False if a setting is missing.
bool    els_axis_limits(stepper_axis_t axis, float *rate, float *accel);

// Spindle counts since the last pass of the loop, and counts per second (0 unless it
// turns forward).
int32_t els_spindle_delta(void);
float   els_spindle_forward_rate(void);

// Z steps per spindle count for a pitch, as an exact ratio from the present settings.
bool    els_thread_ratio(float pitch_mm, int64_t *num, int64_t *den);

// Z waits for the index and then follows the spindle, `offset` counts later. The position
// counts from the start. False if the ratio does not work.
bool    els_thread_begin(int64_t num, int64_t den, bool left_hand, uint32_t offset);
els_fault_code_t els_thread_wait(bool *engaged);
els_fault_code_t els_thread_follow(void);
int32_t els_thread_position(void);
float   els_thread_stopping_steps(void);     // needed to slow down from here

// Slow down to a stop. els_fsm_step() does the work; it is over once els_thread_at_rest().
void    els_thread_brake(void);
bool    els_thread_at_rest(void);

// Stop in the groove, and later carry on in it. Call resume_ready() on every pass while
// held: it keeps count, and is true once the spindle is at the right angle.
void    els_thread_hold(void);
bool    els_thread_resume_ready(bool wanted);

#endif // ELS_SLAVE_H
