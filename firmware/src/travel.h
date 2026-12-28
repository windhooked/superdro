#ifndef TRAVEL_H
#define TRAVEL_H

#include <stdint.h>
#include <stdbool.h>
#include "els_engine.h"   // stepper_axis_t

// Travel limits for Z and X, from {z,x}_travel_{min,max}_mm in the config.
//
// The limits are in machine coordinates, measured by the glass scale so that they
// stay right when an axis is moved by hand. The scales are incremental: machine
// zero has to be set once after every power-up, and there are no limits until then.
// Zeroing or presetting the DRO does not affect machine coordinates.

// Declare the current position to be pos_mm in machine coordinates.
// Returns false for an axis without a scale. Only call while nothing moves.
bool travel_set_home(stepper_axis_t axis, float pos_mm);

bool  travel_homed(stepper_axis_t axis);
float travel_position_mm(stepper_axis_t axis);   // 0 when not homed

// True if a homed axis is at or beyond the limit in this direction.
bool travel_at_limit(stepper_axis_t axis, bool forward);

// Start of a move: convert the limits to steps from here. Core 0, not hot path.
void travel_begin(stepper_axis_t axis);

// Limits in steps from the start of the move (INT32_MIN / INT32_MAX if none).
int32_t travel_min_steps(stepper_axis_t axis);
int32_t travel_max_steps(stepper_axis_t axis);

// Steps left before the limit in this direction, `moved` steps into the move.
// Uses the commanded or the measured position, whichever is closer to the limit.
// Negative when past it. Core 0 hot path.
int32_t travel_room(stepper_axis_t axis, int32_t moved, bool forward);

// False when the scale does not agree with the steps made: reversed or dead scale,
// wrong steps/mm, or an axis that is not coupled. The limits cannot be trusted then.
// Always true when not homed. Core 0 hot path.
bool travel_scale_ok(stepper_axis_t axis, int32_t moved);

void travel_init(void);

#endif // TRAVEL_H
