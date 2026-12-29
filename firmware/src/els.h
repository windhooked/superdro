#ifndef ELS_H
#define ELS_H

#include <stdint.h>
#include <stdbool.h>
#include "els_fsm.h"   // re-exports els_state_t, els_fault_code_t, els_status_t

// ---- Backward-compatible aliases for main.c / protocol.c ----
#define ELS_IDLE       ELS_STATE_IDLE
#define ELS_ENGAGED    ELS_STATE_THREADING_ENGAGED
#define ELS_FEED_HOLD  ELS_STATE_THREADING_HOLD

// Lifecycle (called from main.c)
void        els_init(void);
void        els_update(void);   // Core 0 hot loop — calls els_fsm_step + publish

// Legacy single-axis threading API (protocol.c compatibility)
bool        els_set_pitch(float pitch_mm);
float       els_get_pitch(void);
bool        els_engage(void);       // arms threading with the pitch and starts last set
// Both slow a moving axis down within z_accel_mm_s2, so it travels another v^2 / 2a.
// After els_disengage() the state stays as it is until the axis is at rest, then IDLE.
void        els_disengage(void);
void        els_feed_hold(void);
void        els_resume(void);
els_state_t els_get_state(void);
int32_t     els_get_error(void);    // returns z_backlog (closest analog)

// ---- Extended API ----
// Hand of the next thread. With the spindle turning forward, a right-hand thread (the
// default) moves Z in the negative direction, toward the chuck, and a left-hand one in the
// positive direction. Only when idle.
bool els_set_left_hand(bool left_hand);
bool els_get_left_hand(void);

// Set pitch and starts, then arm. Same thread as els_set_pitch() + els_engage().
bool els_arm_pitch(float pitch_mm, uint8_t starts, uint8_t start_index);
// For the next els_engage(). Setting a different pitch goes back to one start.
void els_set_starts(uint8_t starts, uint8_t start_index);
bool els_arm_threading(int64_t ratio_num, int64_t ratio_den,
                       uint8_t starts, uint8_t start_index);
// direction, with the spindle turning forward: -1 toward the chuck (Z) and the centre (X),
// +1 away from them.
bool els_start_feed(uint32_t feed_um_per_rev, uint8_t axes, int8_t direction);

// Jog for up to duration_ms (max ELS_JOG_MAX_MS), then ramp down. Call again with
// the same axis and direction to keep going, so a lost UI cannot leave an axis
// running. Returns false if that jog is not running afterwards.
#define ELS_JOG_DEFAULT_MS  250
#define ELS_JOG_MAX_MS      5000
bool els_jog_start(stepper_axis_t axis, int8_t direction, uint32_t duration_ms);
void els_jog_stop(stepper_axis_t axis);
bool els_index_to(uint16_t angle_tenths);
bool els_reset_fault(void);    // false if still faulted (E-stop pressed)

// Physical buttons (Core 0, on press)
void els_button_engage(void);      // engage when idle, otherwise stop and release
void els_button_feed_hold(void);   // hold, or resume when held

// Status (Core 1 reads)
const els_status_t *els_status_read(void);

// Cycle start button: starts a cycle that is ready, continues one that waits or holds
void els_button_cycle_start(void);

#endif // ELS_H
