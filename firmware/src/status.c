#include "status.h"
#include "els.h"
#include "encoder.h"
#include "travel.h"

static machine_state_t machine_state(els_state_t st) {
    switch (st) {
        case ELS_STATE_THREADING_ENGAGED: return STATE_THREADING;
        case ELS_STATE_THREADING_HOLD:
        case ELS_STATE_FEED_HOLD:         return STATE_FEED_HOLD;
        case ELS_STATE_JOG:               return STATE_JOGGING;
        case ELS_STATE_CYCLE_RUN:
        case ELS_STATE_CYCLE_WAIT:
        case ELS_STATE_CYCLE_STOP:        return STATE_CYCLE;
        case ELS_STATE_CYCLE_HOLD:        return STATE_FEED_HOLD;
        case ELS_STATE_FAULT:             return STATE_ALARM;
        default:                          return STATE_IDLE;
    }
}

void status_build(status_snapshot_t *out, const els_status_t *els) {
    *out = (status_snapshot_t){
        .x_pos_mm      = x_axis_read().position_mm,
        .z_pos_mm      = z_axis_read().position_mm,
        .rpm           = els->spindle_rpm,
        .state         = els->estop ? STATE_ALARM : machine_state(els->state),
        .feed_hold     = (els->state == ELS_STATE_THREADING_HOLD ||
                          els->state == ELS_STATE_FEED_HOLD ||
                          els->state == ELS_STATE_CYCLE_HOLD),
        .estop         = els->estop,
        .pitch_mm      = els_get_pitch(),
        .left_hand     = els_get_left_hand(),
        .els_state     = els->state,
        .els_fault     = els->fault,
        .z_backlog     = els->z_backlog,
        .x_backlog     = els->x_backlog,
        .z_pos_steps   = els->z_pos_steps,
        .x_pos_steps   = els->x_pos_steps,
        .spindle_count = els->spindle_count,
        .c_pos_steps   = els->c_pos_steps,
        .x_homed       = travel_homed(AXIS_X),
        .z_homed       = travel_homed(AXIS_Z),
        .x_mach_mm     = travel_position_mm(AXIS_X),
        .z_mach_mm     = travel_position_mm(AXIS_Z),
        .index_latched = els->index_latched,
    };
    cycle_status(&out->cycle);
}
