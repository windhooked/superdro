#include "els_fsm.h"
#include "els_slave.h"
#include "cycle.h"
#include "els_engine.h"
#include "els_ramp.h"
#include "follow.h"
#include "jog_ramp.h"
#include "spindle.h"
#include "stepper.h"
#include "safety.h"
#include "config.h"
#include "travel.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include <limits.h>
#include <string.h>

// ---- State ----

static els_state_t      s_state = ELS_STATE_IDLE;
static els_fault_code_t s_fault = ELS_FAULT_NONE;

static els_axis_state_t s_engine[AXIS_COUNT];
static els_ramp_state_t s_c_ramp;               // indexing

// Axes slaved to the spindle
typedef struct {
    follow_t speed;
    bool     reverse;     // moves in the negative direction for a forward spindle
    int8_t   dir;         // direction output: +1, -1, or 0 while changing
    uint32_t dir_us;      // when dir last changed
    uint32_t step_us;     // when a step was last queued or waiting in the queue
    uint32_t period_us;   // period of the last queued step
} slave_t;
static slave_t s_slave[2];                      // AXIS_Z, AXIS_X
#define DIR_SETTLE_US  8u   // direction steady before and after a step pulse

// Current spindle delta (updated each els_fsm_step call from spindle_update caller)
static int32_t  s_spindle_delta  = 0;
static uint32_t s_spindle_rate   = 0;

// Threading config
static int32_t  s_behind      = 0;    // counts the spindle is behind its furthest point
static uint8_t  s_starts      = 1;
static uint8_t  s_start_idx   = 0;

// Feed config
static uint32_t s_feed_um_rev = 0;
static uint8_t  s_feed_axes   = 0; // bitmask: bit0=Z, bit1=X

// Jog config
static stepper_axis_t s_jog_axis = AXIS_Z;
static bool       s_jog_forward   = true;
static jog_ramp_t s_jog_ramp;
static int32_t    s_jog_start_pos = 0;     // position where the jog began
static uint32_t   s_jog_deadline_us = 0;   // stop unless the jog is renewed by then
static uint32_t   s_jog_last_us     = 0;   // when the queue was last seen non-empty
static uint32_t   s_jog_period_us   = 0;   // period of the last queued step

// Feed hold
static els_state_t s_held_state = ELS_STATE_FEED_ENGAGED;  // state to resume to
static int64_t     s_owed = 0;             // held thread: how far the axis is behind the
                                           // spindle, less whole turns. ratio_den is one step
static bool        s_resume_pending = false;

// Slaved axes slowing down to a stop, and what comes after it
static enum { STOP_NONE, STOP_HOLD, STOP_RELEASE } s_stop = STOP_NONE;

// Commands completed by Core 0, so Core 1 can wait for its own
static volatile uint32_t s_cmds_done = 0;
#define CMD_TIMEOUT_US 50000u
static volatile bool s_parked = false;
static volatile bool s_unpark = false;

// Jog speed on an axis whose travel limits are not active yet
#define UNHOMED_JOG_MM_S  5.0f
// Stop this many steps early, so a jog ends just inside the limit
#define JOG_LIMIT_MARGIN  2

// Indexing config
static int32_t s_index_target = 0;
static int32_t s_index_c_start = 0;

// Double-buffered status
static els_status_t s_status_bufs[2];
static volatile els_status_t *s_status_front = &s_status_bufs[0];
static els_status_t *s_status_back  = &s_status_bufs[1];

// ---- Helpers ----

static void __not_in_flash_func(enter_fault)(els_fault_code_t code) {
    s_state = ELS_STATE_FAULT;
    s_fault = code;
    s_stop  = STOP_NONE;
    cycle_abort();
    follow_start(&s_slave[AXIS_Z].speed);
    follow_start(&s_slave[AXIS_X].speed);
    stepper_stop(AXIS_Z);
    stepper_stop(AXIS_X);
    stepper_stop(AXIS_C);
    stepper_enable(AXIS_Z, false);
    stepper_enable(AXIS_X, false);
}

// The direction output may only change between steps, with some time on both sides.
// Returns true once it is safe to queue a step in this direction.
static bool __not_in_flash_func(dir_ready)(stepper_axis_t ax_id, bool forward) {
    slave_t *sl  = &s_slave[ax_id];
    int8_t want  = forward ? 1 : -1;
    uint32_t now = time_us_32();

    if (sl->dir == want) return now - sl->dir_us >= DIR_SETTLE_US;
    if (!stepper_queue_empty(ax_id)) return false;
    if (sl->dir != 0) {
        sl->dir    = 0;          // the last pulse may still be going out
        sl->dir_us = now;
        follow_start(&sl->speed);
    } else if (now - sl->dir_us >= DIR_SETTLE_US) {
        stepper_set_dir(ax_id, forward);
        sl->dir    = want;
        sl->dir_us = now;
    }
    return false;
}

// Move a slaved axis along with the spindle. Returns the fault to raise, if any.
static els_fault_code_t __not_in_flash_func(advance_axis)(stepper_axis_t ax_id) {
    els_axis_state_t *ax  = &s_engine[ax_id];
    slave_t *sl = &s_slave[ax_id];

    int32_t delta = sl->reverse ? -s_spindle_delta : s_spindle_delta;
    if (delta == 0 && ax->backlog == 0) return ELS_FAULT_NONE;

    float v_spindle = (float)s_spindle_rate * ax->steps_per_count;
    bool too_fast   = follow_too_fast(&sl->speed, v_spindle);
    if (too_fast && !sl->speed.synced) return ELS_FAULT_RATE_EXCEEDED;
    ax->backlog_allowance = follow_allowed_lag(&sl->speed, v_spindle);

    if (!els_engine_axis_advance(ax, delta)) {
        return too_fast ? ELS_FAULT_RATE_EXCEEDED : ELS_FAULT_BACKLOG;
    }
    if (ax->backlog == 0) return ELS_FAULT_NONE;

    // The engine checks the commanded position before each step; this checks
    // the measured one
    if (!travel_scale_ok(ax_id, ax->position)) return ELS_FAULT_SCALE_MISMATCH;
    if (travel_room(ax_id, ax->position, ax->backlog > 0) < 0) return ELS_FAULT_SOFT_LIMIT;

    bool forward = ax->backlog > 0;
    if (!dir_ready(ax_id, forward)) return ELS_FAULT_NONE;

    int32_t queued = STEPPER_FIFO_DEPTH - (int32_t)stepper_fifo_free(ax_id);
    while (queued < STEPPER_FIFO_DEPTH && ax->backlog != 0) {
        int32_t due = forward ? ax->backlog : -ax->backlog;
        uint32_t period = follow_next(&sl->speed, v_spindle, due - 1 + queued);
        int32_t pushed = els_engine_axis_flush(ax, period, 1);
        if (pushed < 0) return ELS_FAULT_SOFT_LIMIT;
        if (pushed == 0) break;
        queued++;
        sl->step_us   = time_us_32();
        sl->period_us = period / 125u;
    }
    return ELS_FAULT_NONE;
}

static bool __not_in_flash_func(advance_or_fault)(stepper_axis_t ax_id) {
    els_fault_code_t f = advance_axis(ax_id);
    if (f == ELS_FAULT_NONE) return true;
    enter_fault(f);
    return false;
}

// Speed and acceleration limits, in steps/s and steps/s^2.
bool els_axis_limits(stepper_axis_t axis, float *rate, float *accel) {
    const machine_config_t *cfg = config_get_all();
    if (axis == AXIS_C) {
        *rate  = (float)cfg->c_max_step_rate;
        *accel = *rate;                         // full speed in one second
    } else {
        float per_mm = (axis == AXIS_Z) ? cfg->z_steps_per_mm : cfg->x_steps_per_mm;
        float cap    = (float)((axis == AXIS_Z) ? cfg->z_max_step_rate : cfg->x_max_step_rate);
        *rate  = (axis == AXIS_Z ? cfg->z_max_speed_mm_s : cfg->x_max_speed_mm_s) * per_mm;
        *accel = (axis == AXIS_Z ? cfg->z_accel_mm_s2 : cfg->x_accel_mm_s2) * per_mm;
        if (*rate > cap) *rate = cap;
    }
    return *rate > 0.0f && *accel > 0.0f;
}

static bool jog_limits(stepper_axis_t axis, float *rate, float *accel) {
    if (!els_axis_limits(axis, rate, accel)) return false;
    if (axis != AXIS_C && !travel_homed(axis)) {
        // Nothing would stop a jog at the end of travel: keep it slow
        const machine_config_t *cfg = config_get_all();
        float slow = UNHOMED_JOG_MM_S * ((axis == AXIS_Z) ? cfg->z_steps_per_mm : cfg->x_steps_per_mm);
        if (*rate > slow) *rate = slow;
    }
    return true;
}

// Worked out from the present settings every time, so that a changed belt, leadscrew or
// encoder always counts.
bool els_thread_ratio(float pitch_mm, int64_t *num, int64_t *den) {
    const machine_config_t *cfg = config_get_all();
    int64_t pitch = (int64_t)(pitch_mm * 10000.0f + 0.5f);
    int64_t screw = (int64_t)(cfg->z_leadscrew_pitch_mm * 10000.0f + 0.5f);
    int64_t belt  = (int64_t)(cfg->z_belt_ratio * 100000.0f + 0.5f);
    *num = pitch * cfg->z_steps_per_rev * belt;
    *den = screw * cfg->spindle_counts_per_rev * 100000;
    return *num > 0 && *den > 0;
}

// Get an axis ready to follow the spindle at num/den steps per count.
static bool slave_axis(stepper_axis_t axis, int64_t num, int64_t den) {
    const machine_config_t *cfg = config_get_all();
    float rate, accel;
    if (!els_axis_limits(axis, &rate, &accel)) return false;
    if (!follow_init(&s_slave[axis].speed, rate, accel)) return false;
    travel_begin(axis);
    if (!els_engine_axis_init(&s_engine[axis], axis, num, den,
                              travel_min_steps(axis), travel_max_steps(axis),
                              (int32_t)(axis == AXIS_Z ? cfg->z_backlog_threshold
                                                       : cfg->x_backlog_threshold))) {
        return false;
    }
    s_slave[axis].reverse = false;
    s_slave[axis].dir    = 0;
    s_slave[axis].dir_us = time_us_32();
    stepper_enable(axis, true);
    return true;
}

static void __not_in_flash_func(jog_step)(void) {
    uint32_t now = time_us_32();
    if ((int32_t)(now - s_jog_deadline_us) >= 0) {
        jog_ramp_stop(&s_jog_ramp);
    }

    int32_t moved = s_engine[s_jog_axis].position - s_jog_start_pos;
    if (!travel_scale_ok(s_jog_axis, moved)) {
        enter_fault(ELS_FAULT_SCALE_MISMATCH);
        return;
    }
    int32_t room = travel_room(s_jog_axis, moved, s_jog_forward);

    while (stepper_fifo_free(s_jog_axis) > 0) {
        // Begin to slow down while there is still room to stop
        if (room-- <= (int32_t)s_jog_ramp.n + JOG_LIMIT_MARGIN) jog_ramp_stop(&s_jog_ramp);
        uint32_t period = jog_ramp_next(&s_jog_ramp);
        if (period == 0) break;
        stepper_push_period(s_jog_axis, period);
        s_engine[s_jog_axis].position += s_jog_forward ? 1 : -1;
        s_jog_period_us = period / 125u;
    }

    if (!stepper_queue_empty(s_jog_axis)) {
        s_jog_last_us = now;
    } else if (s_jog_ramp.phase == JOG_RAMP_IDLE &&
               now - s_jog_last_us > s_jog_period_us) {
        // Every queued step has been made: safe to release the drive
        stepper_enable(s_jog_axis, false);
        s_state = ELS_STATE_IDLE;
    }
}

// A spindle at rest or turning slowly rocks back and forth by a few counts. The thread
// only follows it to new ground, so the axis waits meanwhile and loses nothing.
// Returns false once the spindle is really turning back: by more than 1% of a turn.
static bool __not_in_flash_func(thread_progress)(void) {
    int32_t rev       = (int32_t)config_get_all()->spindle_counts_per_rev;
    int32_t tolerance = rev / 100 > 8 ? rev / 100 : 8;
    s_behind -= s_spindle_delta;
    s_spindle_delta = 0;
    if (s_behind < 0) {
        s_spindle_delta = -s_behind;
        s_behind = 0;
    }
    return s_behind <= tolerance;
}

// ---- Stopping slaved axes ----

static inline int64_t __not_in_flash_func(turn_units)(void) {
    return (int64_t)config_get_all()->spindle_counts_per_rev * s_engine[AXIS_Z].ratio_num;
}

// Slow one axis down. Returns true once it is at rest and its last step is over.
static bool __not_in_flash_func(brake_axis)(stepper_axis_t ax_id) {
    els_axis_state_t *ax = &s_engine[ax_id];
    slave_t *sl  = &s_slave[ax_id];
    uint32_t now = time_us_32();
    bool forward = sl->dir > 0;

    while (sl->speed.v > 0.0f && stepper_fifo_free(ax_id) > 0) {
        if (travel_room(ax_id, ax->position, forward) <= 0) {
            follow_start(&sl->speed);      // never past a limit, not even to slow down
            break;
        }
        uint32_t period = follow_slow_down(&sl->speed);
        if (period == 0) break;
        stepper_push_period(ax_id, period);
        ax->position += forward ? 1 : -1;
        if (ax_id == AXIS_Z) s_owed -= ax->ratio_den;
        sl->period_us = period / 125u;
    }
    if (!stepper_queue_empty(ax_id)) sl->step_us = now;
    return sl->speed.v <= 0.0f && stepper_queue_empty(ax_id) &&
           now - sl->step_us >= sl->period_us;
}

// Slow down, and once at rest hold or release the axes
static void __not_in_flash_func(stop_step)(void) {
    for (int a = AXIS_Z; a <= AXIS_X; a++) {
        if (s_slave[a].speed.v > 0.0f && !travel_scale_ok((stepper_axis_t)a, s_engine[a].position)) {
            enter_fault(ELS_FAULT_SCALE_MISMATCH);
            return;
        }
    }
    bool z = brake_axis(AXIS_Z);
    bool x = brake_axis(AXIS_X);
    if (!z || !x) return;
    if (s_stop == STOP_RELEASE) {
        stepper_enable(AXIS_Z, false);
        stepper_enable(AXIS_X, false);
        s_state = ELS_STATE_IDLE;
    }
    s_stop = STOP_NONE;
}

// Stop following the spindle and begin to slow down. Can also turn a hold into a release.
static void __not_in_flash_func(begin_stop)(bool release) {
    bool stopping = s_stop != STOP_NONE;
    s_stop = release ? STOP_RELEASE : STOP_HOLD;
    if (!stopping) {
        uint32_t now = time_us_32();
        for (int a = AXIS_Z; a <= AXIS_X; a++) {
            s_engine[a].backlog = 0;
            follow_brake(&s_slave[a].speed, now - s_slave[a].step_us);
        }
    }
    stop_step();      // an axis that is not moving has stopped already
}

// Stop in the thread, noting how far the axis is behind the spindle
static void __not_in_flash_func(hold_thread)(void) {
    const els_axis_state_t *ax = &s_engine[AXIS_Z];
    s_owed = (int64_t)ax->backlog * ax->ratio_den + ax->accumulator;
    if (s_slave[AXIS_Z].reverse) s_owed = -s_owed;
    s_owed -= (int64_t)s_behind * ax->ratio_num;
    s_resume_pending = false;
    begin_stop(false);
}

// Keep count of what a held thread owes, through the slowing down and the wait. Once a
// resume is requested, carry on when that is a whole number of turns: the tool then meets
// the same groove. Those turns are dropped, the rest is left to the engine.
static bool __not_in_flash_func(thread_resume_ready)(void) {
    int64_t turn = turn_units();
    if (turn <= 0) return false;
    s_owed += (int64_t)s_spindle_delta * s_engine[AXIS_Z].ratio_num;
    bool passed = s_owed >= turn;
    while (s_owed >= turn) s_owed -= turn;
    while (s_owed < 0)     s_owed += turn;
    if (!passed || !s_resume_pending || s_stop != STOP_NONE) return false;

    els_axis_state_t *ax = &s_engine[AXIS_Z];
    int sign = s_slave[AXIS_Z].reverse ? -1 : 1;
    int32_t steps = 0;
    while (s_owed >= ax->ratio_den) { s_owed -= ax->ratio_den; steps++; }
    ax->backlog     = sign * steps;
    ax->accumulator = sign * s_owed;
    s_spindle_delta = 0;              // counted above
    return true;
}

static void __not_in_flash_func(resume_feed)(void) {
    s_resume_pending = false;
    follow_start(&s_slave[AXIS_Z].speed);
    follow_start(&s_slave[AXIS_X].speed);
    s_state = s_held_state;
}

// ---- For the turning cycles ----

int32_t __not_in_flash_func(els_spindle_delta)(void) {
    return s_spindle_delta;
}

float __not_in_flash_func(els_spindle_forward_rate)(void) {
    return spindle_direction() > 0 ? (float)s_spindle_rate : 0.0f;
}

bool __not_in_flash_func(els_thread_begin)(int64_t num, int64_t den, bool left_hand, uint32_t offset) {
    if (!slave_axis(AXIS_Z, num, den)) return false;
    s_slave[AXIS_Z].reverse = !left_hand;          // toward the chuck
    s_behind = 0;
    spindle_arm_start_offset(offset);
    return true;
}

// The thread is measured from the index
static void __not_in_flash_func(thread_engage)(void) {
    s_behind = 0;
    spindle_index_latch_clear();
    els_engine_axis_reset(&s_engine[AXIS_Z]);
}

els_fault_code_t __not_in_flash_func(els_thread_wait)(bool *engaged) {
    if (spindle_index_fault()) return ELS_FAULT_INDEX_LOST;
    *engaged = spindle_index_latched();
    if (*engaged) thread_engage();
    else if (!thread_progress()) return ELS_FAULT_REVERSAL;
    return ELS_FAULT_NONE;
}

els_fault_code_t __not_in_flash_func(els_thread_follow)(void) {
    if (spindle_index_fault()) return ELS_FAULT_INDEX_LOST;
    if (!thread_progress()) return ELS_FAULT_REVERSAL;
    return advance_axis(AXIS_Z);
}

int32_t __not_in_flash_func(els_thread_position)(void) {
    return s_engine[AXIS_Z].position;
}

float __not_in_flash_func(els_thread_stopping_steps)(void) {
    const follow_t *f = &s_slave[AXIS_Z].speed;
    return f->v * f->v / (2.0f * f->accel);
}

void __not_in_flash_func(els_thread_brake)(void) {
    begin_stop(false);
}

bool __not_in_flash_func(els_thread_at_rest)(void) {
    return s_stop == STOP_NONE;
}

void __not_in_flash_func(els_thread_hold)(void) {
    hold_thread();
}

bool __not_in_flash_func(els_thread_resume_ready)(bool wanted) {
    s_resume_pending = wanted;
    if (!thread_resume_ready()) return false;
    s_resume_pending = false;
    s_behind = 0;
    follow_start(&s_slave[AXIS_Z].speed);
    return true;
}

// Runs from RAM only, touching nothing in flash, until Core 1 is done.
static void __no_inline_not_in_flash_func(park_core0)(void) {
    uint32_t irq = save_and_disable_interrupts();
    // Erasing can take longer than the normal timeout. The main loop's next
    // feed restores it.
    watchdog_hw->load = 0xFFFFFFu;
    s_parked = true;
    while (!s_unpark) tight_loop_contents();
    s_parked = false;
    restore_interrupts(irq);
}

static void __not_in_flash_func(process_command)(uint32_t word) {
    els_cmd_opcode_t op = (els_cmd_opcode_t)(word >> 24);
    uint32_t payload    = word & 0x00FFFFFFu;

    const machine_config_t *cfg = config_get_all();

    if (cycle_state(s_state) || op == CMD_CYCLE_READY) {
        els_state_t next = cycle_command(op, payload, s_state);
        if (s_state != ELS_STATE_FAULT) s_state = next;    // slowing down can raise an alarm
        return;
    }

    switch (op) {
    case CMD_ARM_THREADING: {
        if (s_state != ELS_STATE_IDLE) break;
        uint8_t tidx = (uint8_t)(payload & 0xFF);
        if (tidx >= cfg->thread_table_count) {
            enter_fault(ELS_FAULT_BAD_RATIO);
            break;
        }
        int64_t num = cfg->thread_table[tidx].ratio_num;
        int64_t den = cfg->thread_table[tidx].ratio_den;
        s_starts    = cfg->thread_table[tidx].starts;

        if (cfg->spindle_counts_per_rev % s_starts != 0) {
            enter_fault(ELS_FAULT_MULTISTART_PPR);
            break;
        }
        if (!slave_axis(AXIS_Z, num, den)) {
            enter_fault(ELS_FAULT_BAD_RATIO);
            break;
        }
        s_slave[AXIS_Z].reverse = (payload & ARM_LEFT_HAND) == 0;   // toward the chuck
        s_behind = 0;

        uint32_t offset_pulses = (uint32_t)(s_start_idx *
            (cfg->spindle_counts_per_rev / s_starts));
        spindle_arm_start_offset(offset_pulses);

        s_state = ELS_STATE_THREADING_ARMED;
        break;
    }
    case CMD_SET_STARTS:
        s_starts    = (uint8_t)((payload >> 8) & 0xFF);
        s_start_idx = (uint8_t)(payload & 0xFF);
        break;

    case CMD_START_FEED: {
        if (s_state != ELS_STATE_IDLE) break;
        s_feed_um_rev = (payload >> 8) & 0xFFFF;
        s_feed_axes   = payload & 0x03;
        bool reverse  = (payload & FEED_POSITIVE) == 0;

        if (s_feed_axes & 0x01) {
            int64_t num = (int64_t)s_feed_um_rev * cfg->z_steps_per_mm;
            int64_t den = 1000LL * cfg->spindle_counts_per_rev;
            if (!slave_axis(AXIS_Z, num, den)) {
                enter_fault(ELS_FAULT_BAD_RATIO); break;
            }
            s_slave[AXIS_Z].reverse = reverse;
        }
        if (s_feed_axes & 0x02) {
            int64_t num = (int64_t)s_feed_um_rev * cfg->x_steps_per_mm;
            int64_t den = 1000LL * cfg->spindle_counts_per_rev;
            if (!slave_axis(AXIS_X, num, den)) {
                enter_fault(ELS_FAULT_BAD_RATIO); break;
            }
            s_slave[AXIS_X].reverse = reverse;
        }
        s_state = ELS_STATE_FEED_ENGAGED;
        break;
    }
    case CMD_JOG_START: {
        stepper_axis_t axis = (stepper_axis_t)((payload >> 4) & 0x0F);
        bool     fwd   = (payload & 0x01) != 0;
        uint32_t until = time_us_32() + ((payload >> 8) & 0xFFFFu) * 1000u;

        if (els_fsm_jogging(axis, fwd)) {
            s_jog_deadline_us = until;   // renewed: keep going
            break;
        }
        float rate, accel;
        if (s_state != ELS_STATE_IDLE || axis >= AXIS_COUNT) break;
        if (!stepper_queue_empty(axis)) break;   // earlier steps still going out
        if (!jog_limits(axis, &rate, &accel)) break;
        travel_begin(axis);
        if (travel_room(axis, 0, fwd) <= JOG_LIMIT_MARGIN + 1) break;   // at the limit
        if (!jog_ramp_start(&s_jog_ramp, rate, accel)) break;

        s_jog_axis        = axis;
        s_jog_forward     = fwd;
        s_jog_start_pos   = s_engine[axis].position;
        s_jog_deadline_us = until;
        s_jog_last_us     = time_us_32();
        s_jog_period_us   = 0;
        stepper_enable(axis, true);
        stepper_set_dir(axis, fwd);
        s_state = ELS_STATE_JOG;
        break;
    }
    case CMD_JOG_STOP:
        if (s_state == ELS_STATE_JOG) jog_ramp_stop(&s_jog_ramp);
        break;

    case CMD_INDEX_TO: {
        if (s_state != ELS_STATE_IDLE) break;
        const machine_config_t *c = config_get_all();
        uint16_t angle_tenths = (uint16_t)(payload & 0xFFFF);
        // target in encoder counts = angle_tenths × PPR × 4 / 3600
        s_index_target = (int32_t)(
            (uint64_t)angle_tenths * c->spindle_counts_per_rev / 3600u);
        s_index_c_start = spindle_read_count();
        spindle_index_check_start();
        stepper_enable(AXIS_C, true);
        els_ramp_engage(&s_c_ramp);
        s_state = ELS_STATE_INDEXING;
        break;
    }
    case CMD_DISARM:
        if (s_state == ELS_STATE_THREADING_ARMED) {
            stepper_enable(AXIS_Z, false);
            s_state = ELS_STATE_IDLE;
        }
        break;

    case CMD_DISENGAGE:
        if (s_state == ELS_STATE_JOG) {
            jog_ramp_stop(&s_jog_ramp);
        } else if (s_state == ELS_STATE_INDEXING) {
            s_state = ELS_STATE_IDLE;
        } else if (s_state == ELS_STATE_THREADING_ARMED   ||
            s_state == ELS_STATE_THREADING_ENGAGED ||
            s_state == ELS_STATE_THREADING_HOLD    ||
            s_state == ELS_STATE_FEED_ENGAGED      ||
            s_state == ELS_STATE_FEED_HOLD         ||
            s_state == ELS_STATE_TAPER_ENGAGED) {
            begin_stop(true);              // the state changes once at rest
        }
        break;

    case CMD_FEED_HOLD:
        // Stops every kind of motion
        if (s_stop == STOP_RELEASE) break; // already stopping for good
        switch (s_state) {
        case ELS_STATE_THREADING_ENGAGED:
            s_state = ELS_STATE_THREADING_HOLD;
            hold_thread();
            break;
        case ELS_STATE_THREADING_HOLD:
        case ELS_STATE_FEED_HOLD:
            s_resume_pending = false;
            break;
        case ELS_STATE_FEED_ENGAGED:
        case ELS_STATE_TAPER_ENGAGED:
            s_held_state = s_state;
            s_resume_pending = false;
            s_state = ELS_STATE_FEED_HOLD;
            begin_stop(false);
            break;
        case ELS_STATE_THREADING_ARMED:
            // Not cutting yet, but would start by itself at the next index
            process_command((uint32_t)CMD_DISARM << 24);
            break;
        case ELS_STATE_JOG:
        case ELS_STATE_INDEXING:
            process_command((uint32_t)CMD_DISENGAGE << 24);
            break;
        default:
            break;
        }
        break;

    case CMD_RESUME:
        if (s_stop == STOP_RELEASE) break;
        if (s_state == ELS_STATE_THREADING_HOLD) {
            s_resume_pending = true;   // see thread_resume_ready()
        } else if (s_state == ELS_STATE_FEED_HOLD) {
            if (s_stop == STOP_NONE) resume_feed();
            else s_resume_pending = true;  // once it has stopped
        }
        break;

    case CMD_RESET_FAULT:
        // Refused while the E-stop is still pressed or disconnected
        if (s_state == ELS_STATE_FAULT && safety_alarm_clear()) {
            s_fault = ELS_FAULT_NONE;
            s_state = ELS_STATE_IDLE;
        }
        break;

    case CMD_PARK:
        if (s_state == ELS_STATE_IDLE || s_state == ELS_STATE_FAULT) park_core0();
        break;

    default:
        break;
    }
}

// ---- Public API ----

void els_fsm_init(void) {
    const machine_config_t *cfg = config_get_all();

    s_state = ELS_STATE_IDLE;
    s_fault = ELS_FAULT_NONE;
    s_resume_pending = false;
    s_stop = STOP_NONE;
    s_jog_ramp.phase = JOG_RAMP_IDLE;
    memset(s_engine, 0, sizeof(s_engine));
    travel_init();
    cycle_init();

    memset(s_slave, 0, sizeof(s_slave));
    els_ramp_init(&s_c_ramp, cfg->c_ramp_min_delay, 2500000u, cfg->c_ramp_delta);

    s_status_front = &s_status_bufs[0];
    s_status_back  = &s_status_bufs[1];
    memset(s_status_bufs, 0, sizeof(s_status_bufs));
}

void __not_in_flash_func(els_fsm_step)(void) {
    s_spindle_delta = spindle_update();
    s_spindle_rate  = spindle_read_rate_eps();

    // Poll inter-core FIFO for commands from Core 1
    while (multicore_fifo_rvalid()) {
        process_command(multicore_fifo_pop_blocking());
        s_cmds_done++;
    }

    // E-stop guard (any state, including IDLE, so that motion commands are
    // refused until the operator resets)
    if (safety_estop_active() && s_state != ELS_STATE_FAULT) {
        enter_fault(ELS_FAULT_ESTOP);
        return;
    }

    if (s_stop != STOP_NONE) {
        stop_step();
        if (s_stop == STOP_RELEASE) return;
    }

    switch (s_state) {

    case ELS_STATE_THREADING_ARMED:
        if (spindle_index_fault()) {
            enter_fault(ELS_FAULT_INDEX_LOST);
            break;
        }
        if (spindle_index_latched()) {
            thread_engage();
            s_state = ELS_STATE_THREADING_ENGAGED;
            // fall through to advance on this tick
        } else {
            if (!thread_progress()) enter_fault(ELS_FAULT_REVERSAL);
            break;
        }
        // fall through

    case ELS_STATE_THREADING_ENGAGED:
        if (spindle_index_fault()) {
            enter_fault(ELS_FAULT_INDEX_LOST);
            break;
        }
        if (!thread_progress()) {
            enter_fault(ELS_FAULT_REVERSAL);
            break;
        }
        advance_or_fault(AXIS_Z);
        break;

    case ELS_STATE_THREADING_HOLD:
        // Slowing down or at rest, spindle may be running
        if (!thread_resume_ready()) break;
        s_resume_pending = false;
        if (spindle_index_fault()) {   // the angle can no longer be trusted
            enter_fault(ELS_FAULT_INDEX_LOST);
            break;
        }
        s_behind = 0;
        follow_start(&s_slave[AXIS_Z].speed);
        s_state = ELS_STATE_THREADING_ENGAGED;
        advance_or_fault(AXIS_Z);
        break;

    case ELS_STATE_FEED_HOLD:
        if (s_resume_pending && s_stop == STOP_NONE) resume_feed();
        break;

    case ELS_STATE_FEED_ENGAGED:
        // Tracks reversal (both directions)
        if (s_feed_axes & 0x01) {
            if (!advance_or_fault(AXIS_Z)) break;
        }
        if (s_feed_axes & 0x02) {
            if (!advance_or_fault(AXIS_X)) break;
        }
        break;

    case ELS_STATE_TAPER_ENGAGED:
        if (advance_or_fault(AXIS_Z)) advance_or_fault(AXIS_X);
        break;

    case ELS_STATE_JOG:
        jog_step();
        break;

    case ELS_STATE_INDEXING: {
        if (spindle_index_fault()) {
            enter_fault(ELS_FAULT_INDEX_LOST);
            break;
        }
        int32_t current = spindle_read_count() - s_index_c_start;
        int32_t error   = s_index_target - current;

        if (error == 0) {
            // At target: hold (FIFO empty → PIO blocks, motor holds torque)
            break;
        }

        bool fwd = (error > 0);
        stepper_set_dir(AXIS_C, fwd);

        uint32_t delay = els_ramp_step(&s_c_ramp);
        if (delay != UINT32_MAX) {
            stepper_push(AXIS_C, delay);
        }
        break;
    }

    case ELS_STATE_CYCLE_READY:
    case ELS_STATE_CYCLE_RUN:
    case ELS_STATE_CYCLE_WAIT:
    case ELS_STATE_CYCLE_HOLD:
    case ELS_STATE_CYCLE_STOP: {
        els_fault_code_t fault = ELS_FAULT_NONE;
        els_state_t next = cycle_step(s_state, &fault);
        if (fault != ELS_FAULT_NONE) enter_fault(fault);
        else if (s_state != ELS_STATE_FAULT) s_state = next;
        break;
    }

    case ELS_STATE_IDLE:
    case ELS_STATE_FAULT:
        break;
    }
}

void __not_in_flash_func(els_fsm_event)(els_cmd_opcode_t cmd, uint32_t payload) {
    uint32_t word = ((uint32_t)cmd << 24) | (payload & 0x00FFFFFFu);
    if (get_core_num() == 0) {
        process_command(word);
        return;
    }
    uint32_t before = s_cmds_done;
    uint32_t start  = time_us_32();
    multicore_fifo_push_blocking(word);
    while (s_cmds_done == before && time_us_32() - start < CMD_TIMEOUT_US) {
        tight_loop_contents();
    }
}

bool els_fsm_park_core0(void) {
    if (get_core_num() == 0) {
        return s_state == ELS_STATE_IDLE || s_state == ELS_STATE_FAULT;
    }
    uint32_t before = s_cmds_done;
    uint32_t start  = time_us_32();
    s_unpark = false;
    multicore_fifo_push_blocking((uint32_t)CMD_PARK << 24);
    while (!s_parked && s_cmds_done == before && time_us_32() - start < CMD_TIMEOUT_US) {
        tight_loop_contents();
    }
    if (s_parked) return true;
    s_unpark = true;   // in case Core 0 gets to it after all
    return false;
}

void els_fsm_release_core0(void) {
    s_unpark = true;
}

bool __not_in_flash_func(els_fsm_jogging)(stepper_axis_t axis, bool forward) {
    return s_state == ELS_STATE_JOG && s_jog_axis == axis &&
           s_jog_forward == forward && !jog_ramp_stopping(&s_jog_ramp);
}

bool els_fsm_resume_pending(void) {
    return (s_state == ELS_STATE_THREADING_HOLD || s_state == ELS_STATE_FEED_HOLD) &&
           s_resume_pending;
}

els_state_t els_fsm_get_state(void) {
    return s_state;
}

els_fault_code_t els_fsm_get_fault(void) {
    return s_fault;
}

void __not_in_flash_func(els_fsm_publish_status)(float spindle_rpm) {
    s_status_back->state         = s_state;
    s_status_back->fault         = s_fault;
    s_status_back->z_pos_steps   = s_engine[AXIS_Z].position;
    s_status_back->x_pos_steps   = s_engine[AXIS_X].position;
    s_status_back->c_pos_steps   = s_engine[AXIS_C].position;
    s_status_back->spindle_count = spindle_read_count();
    s_status_back->spindle_rpm   = spindle_rpm;
    s_status_back->z_backlog     = s_engine[AXIS_Z].backlog;
    s_status_back->x_backlog     = s_engine[AXIS_X].backlog;
    s_status_back->index_latched = spindle_index_latched();
    s_status_back->estop         = safety_estop_active();

    // Atomic pointer swap: publish back buffer
    els_status_t *tmp = (els_status_t *)s_status_front;
    s_status_front = s_status_back;
    s_status_back  = tmp;
}

const els_status_t *els_fsm_status_read(void) {
    return (const els_status_t *)s_status_front;
}
