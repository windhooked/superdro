#include "travel.h"
#include <limits.h>
#include <math.h>
#include "config.h"
#include "encoder.h"
#include "pico/stdlib.h"

// How far scale and steps may disagree: backlash and settling, plus 1/16 of the move
#define MISMATCH_MM     2.0f
#define MISMATCH_SHIFT  4
#define AT_LIMIT_MM     0.05f

typedef struct {
    // Set by the operator
    volatile bool    homed;
    volatile int32_t home_count;      // raw scale count at machine zero

    // Fixed at the start of each move
    bool     limited;
    int32_t  start_count;
    int32_t  steps_per_count_q16;
    int32_t  min_steps, max_steps;    // relative to the start
    int32_t  mismatch_steps;
} travel_axis_t;

static travel_axis_t s_axes[2];       // AXIS_Z, AXIS_X

static inline bool has_scale(stepper_axis_t axis) {
    return axis == AXIS_Z || axis == AXIS_X;
}

static inline int32_t __not_in_flash_func(raw_count)(stepper_axis_t axis) {
    return axis == AXIS_Z ? z_axis_raw() : x_axis_raw();
}

static float resolution_mm(stepper_axis_t axis) {
    const machine_config_t *cfg = config_get_all();
    return axis == AXIS_Z ? cfg->z_scale_resolution_mm : cfg->x_scale_resolution_mm;
}

static void limits_mm(stepper_axis_t axis, float *min, float *max) {
    const machine_config_t *cfg = config_get_all();
    *min = axis == AXIS_Z ? cfg->z_travel_min_mm : cfg->x_travel_min_mm;
    *max = axis == AXIS_Z ? cfg->z_travel_max_mm : cfg->x_travel_max_mm;
}

static int32_t to_steps(float steps) {
    if (steps >=  2.0e9f) return  2000000000;
    if (steps <= -2.0e9f) return -2000000000;
    return (int32_t)steps;            // toward zero: never past the limit
}

void travel_init(void) {
    for (int i = 0; i < 2; i++) s_axes[i] = (travel_axis_t){0};
}

bool travel_set_home(stepper_axis_t axis, float pos_mm) {
    if (!has_scale(axis)) return false;
    float res = resolution_mm(axis);
    if (!(res > 0.0f) || !isfinite(pos_mm)) return false;
    s_axes[axis].home_count = raw_count(axis) - (int32_t)lroundf(pos_mm / res);
    s_axes[axis].homed = true;
    return true;
}

bool travel_homed(stepper_axis_t axis) {
    return has_scale(axis) && s_axes[axis].homed;
}

float travel_position_mm(stepper_axis_t axis) {
    if (!travel_homed(axis)) return 0.0f;
    return (float)(raw_count(axis) - s_axes[axis].home_count) * resolution_mm(axis);
}

bool travel_at_limit(stepper_axis_t axis, bool forward) {
    if (!travel_homed(axis)) return false;
    float min, max, pos = travel_position_mm(axis);
    limits_mm(axis, &min, &max);
    return forward ? pos >= max - AT_LIMIT_MM : pos <= min + AT_LIMIT_MM;
}

void travel_begin(stepper_axis_t axis) {
    if (!has_scale(axis)) return;
    travel_axis_t *t = &s_axes[axis];
    const machine_config_t *cfg = config_get_all();
    float per_mm = axis == AXIS_Z ? cfg->z_steps_per_mm : cfg->x_steps_per_mm;

    t->limited = t->homed;
    if (!t->limited) return;

    float min, max;
    limits_mm(axis, &min, &max);
    t->start_count = raw_count(axis);
    float pos = (float)(t->start_count - t->home_count) * resolution_mm(axis);
    t->min_steps = to_steps((min - pos) * per_mm);
    t->max_steps = to_steps((max - pos) * per_mm);
    t->steps_per_count_q16 = to_steps(resolution_mm(axis) * per_mm * 65536.0f);
    t->mismatch_steps = to_steps(MISMATCH_MM * per_mm);
}

int32_t travel_min_steps(stepper_axis_t axis) {
    return has_scale(axis) && s_axes[axis].limited ? s_axes[axis].min_steps : INT32_MIN;
}

int32_t travel_max_steps(stepper_axis_t axis) {
    return has_scale(axis) && s_axes[axis].limited ? s_axes[axis].max_steps : INT32_MAX;
}

static inline int32_t __not_in_flash_func(measured_steps)(stepper_axis_t axis) {
    const travel_axis_t *t = &s_axes[axis];
    return (int32_t)(((int64_t)(raw_count(axis) - t->start_count)
                      * t->steps_per_count_q16) >> 16);
}

int32_t __not_in_flash_func(travel_room)(stepper_axis_t axis, int32_t moved, bool forward) {
    if (!has_scale(axis) || !s_axes[axis].limited) return INT32_MAX;
    const travel_axis_t *t = &s_axes[axis];
    int32_t measured = measured_steps(axis);
    if (forward) return t->max_steps - (measured > moved ? measured : moved);
    return (measured < moved ? measured : moved) - t->min_steps;
}

bool __not_in_flash_func(travel_scale_ok)(stepper_axis_t axis, int32_t moved) {
    if (!has_scale(axis) || !s_axes[axis].limited) return true;
    int32_t diff  = measured_steps(axis) - moved;
    int32_t total = moved < 0 ? -moved : moved;
    if (diff < 0) diff = -diff;
    return diff <= s_axes[axis].mismatch_steps + (total >> MISMATCH_SHIFT);
}
