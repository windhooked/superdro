#include "els_fsm.h"
#include "els_engine.h"
#include "els_ramp.h"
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

// Per-axis engine + ramp
static els_axis_state_t s_engine[AXIS_COUNT];
static els_ramp_state_t s_ramp[AXIS_COUNT];

// Current spindle delta (updated each els_fsm_step call from spindle_update caller)
static int32_t  s_spindle_delta  = 0;
static uint32_t s_spindle_rate   = 0;

// Threading config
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
static int32_t     s_hold_phase = 0;       // spindle counts since the hold, mod one rev
static bool        s_resume_pending = false;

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
    bool was_idle = (s_state == ELS_STATE_IDLE);
    s_state = ELS_STATE_FAULT;
    s_fault = code;
    // Nothing is stepping in IDLE, and stepper_stop() re-initialises the PIO,
    // which can put a pulse on the C-axis output (it has no enable line)
    if (!was_idle) {
        stepper_stop(AXIS_Z);
        stepper_stop(AXIS_X);
        stepper_stop(AXIS_C);
    }
    stepper_enable(AXIS_Z, false);
    stepper_enable(AXIS_X, false);
}

// Move a slaved axis along with the spindle. Returns the fault to raise, if any.
static els_fault_code_t __not_in_flash_func(advance_axis)(stepper_axis_t ax_id) {
    els_axis_state_t *ax  = &s_engine[ax_id];
    els_ramp_state_t *rmp = &s_ramp[ax_id];

    if (!els_engine_axis_advance(ax, s_spindle_delta, s_spindle_rate) ||
        els_engine_axis_backlog_fault(ax)) {
        return ELS_FAULT_BACKLOG;
    }
    if (ax->backlog == 0) return ELS_FAULT_NONE;

    // The engine checks the commanded position before each step; this checks
    // the measured one
    if (!travel_scale_ok(ax_id, ax->position)) return ELS_FAULT_SCALE_MISMATCH;
    if (travel_room(ax_id, ax->position, ax->backlog > 0) < 0) return ELS_FAULT_SOFT_LIMIT;

    uint32_t eff = els_ramp_floor(rmp, ax->predicted_delay);
    int32_t pushed = els_engine_axis_flush(ax, eff, stepper_fifo_free(ax_id));
    return pushed < 0 ? ELS_FAULT_SOFT_LIMIT : ELS_FAULT_NONE;
}

static bool __not_in_flash_func(advance_or_fault)(stepper_axis_t ax_id) {
    els_fault_code_t f = advance_axis(ax_id);
    if (f == ELS_FAULT_NONE) return true;
    enter_fault(f);
    return false;
}

// Constant-acceleration limits for a jog, in steps/s and steps/s^2.
// There are no X settings for these, so X uses the Z speed and acceleration.
static bool jog_limits(stepper_axis_t axis, float *rate, float *accel) {
    const machine_config_t *cfg = config_get_all();
    if (axis == AXIS_C) {
        *rate  = (float)cfg->c_max_step_rate;
        *accel = *rate;                         // full speed in one second
    } else {
        float per_mm = (axis == AXIS_Z) ? cfg->z_steps_per_mm : cfg->x_steps_per_mm;
        float cap    = (float)((axis == AXIS_Z) ? cfg->z_max_step_rate : cfg->x_max_step_rate);
        *rate  = cfg->z_max_speed_mm_s * per_mm;
        *accel = cfg->z_accel_mm_s2 * per_mm;
        // Nothing would stop a jog at the end of travel: keep it slow
        if (!travel_homed(axis) && *rate > UNHOMED_JOG_MM_S * per_mm) {
            *rate = UNHOMED_JOG_MM_S * per_mm;
        }
        if (*rate > cap) *rate = cap;
    }
    return *rate > 0.0f && *accel > 0.0f;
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

// Count spindle movement during a hold. Once a resume is requested, carry on when
// the spindle is back at the angle where the hold began: the axis has not moved
// and is then a whole number of leads behind, so the tool meets the same groove.
static bool __not_in_flash_func(thread_resume_ready)(void) {
    int32_t rev = (int32_t)config_get_all()->spindle_counts_per_rev;
    if (rev <= 0) return false;
    s_hold_phase += s_spindle_delta;
    bool passed = s_hold_phase >= rev;
    while (s_hold_phase >= rev) s_hold_phase -= rev;
    while (s_hold_phase < 0)    s_hold_phase += rev;
    if (!passed || !s_resume_pending) return false;

    s_spindle_delta = s_hold_phase;   // counts since passing the hold angle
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
        travel_begin(AXIS_Z);
        if (!els_engine_axis_init(&s_engine[AXIS_Z], AXIS_Z, num, den,
                                   travel_min_steps(AXIS_Z), travel_max_steps(AXIS_Z),
                                   (int32_t)cfg->z_backlog_threshold)) {
            enter_fault(ELS_FAULT_BAD_RATIO);
            break;
        }

        uint32_t offset_pulses = (uint32_t)(s_start_idx *
            (cfg->spindle_counts_per_rev / s_starts));
        spindle_arm_start_offset(offset_pulses);

        els_ramp_engage(&s_ramp[AXIS_Z]);
        stepper_enable(AXIS_Z, true);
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
        s_feed_axes   = payload & 0xFF;

        if (s_feed_axes & 0x01) {
            int64_t num = (int64_t)s_feed_um_rev * cfg->z_steps_per_mm;
            int64_t den = 1000LL * cfg->spindle_counts_per_rev;
            travel_begin(AXIS_Z);
            if (!els_engine_axis_init(&s_engine[AXIS_Z], AXIS_Z, num, den,
                                       travel_min_steps(AXIS_Z), travel_max_steps(AXIS_Z),
                                       (int32_t)cfg->z_backlog_threshold)) {
                enter_fault(ELS_FAULT_BAD_RATIO); break;
            }
            els_engine_axis_reset(&s_engine[AXIS_Z]);
            els_ramp_engage(&s_ramp[AXIS_Z]);
            stepper_enable(AXIS_Z, true);
        }
        if (s_feed_axes & 0x02) {
            int64_t num = (int64_t)s_feed_um_rev * cfg->x_steps_per_mm;
            int64_t den = 1000LL * cfg->spindle_counts_per_rev;
            travel_begin(AXIS_X);
            if (!els_engine_axis_init(&s_engine[AXIS_X], AXIS_X, num, den,
                                       travel_min_steps(AXIS_X), travel_max_steps(AXIS_X),
                                       (int32_t)cfg->x_backlog_threshold)) {
                enter_fault(ELS_FAULT_BAD_RATIO); break;
            }
            els_engine_axis_reset(&s_engine[AXIS_X]);
            els_ramp_engage(&s_ramp[AXIS_X]);
            stepper_enable(AXIS_X, true);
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
        stepper_enable(AXIS_C, true);
        els_ramp_engage(&s_ramp[AXIS_C]);
        s_state = ELS_STATE_INDEXING;
        break;
    }
    case CMD_DISARM:
        if (s_state == ELS_STATE_THREADING_ARMED) {
            els_ramp_disengage(&s_ramp[AXIS_Z]);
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
            els_ramp_disengage(&s_ramp[AXIS_Z]);
            els_ramp_disengage(&s_ramp[AXIS_X]);
            stepper_stop(AXIS_Z);
            stepper_stop(AXIS_X);
            stepper_enable(AXIS_Z, false);
            stepper_enable(AXIS_X, false);
            s_state = ELS_STATE_IDLE;
        }
        break;

    case CMD_FEED_HOLD:
        // Stops every kind of motion. Slaved axes just get no new steps: the few
        // already queued finish, so the step count stays true.
        switch (s_state) {
        case ELS_STATE_THREADING_ENGAGED:
            s_hold_phase = 0;
            s_resume_pending = false;
            s_state = ELS_STATE_THREADING_HOLD;
            break;
        case ELS_STATE_THREADING_HOLD:
            s_resume_pending = false;
            break;
        case ELS_STATE_FEED_ENGAGED:
        case ELS_STATE_TAPER_ENGAGED:
            s_held_state = s_state;
            s_state = ELS_STATE_FEED_HOLD;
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
        if (s_state == ELS_STATE_THREADING_HOLD) {
            s_resume_pending = true;   // see thread_resume_ready()
        } else if (s_state == ELS_STATE_FEED_HOLD) {
            els_ramp_engage(&s_ramp[AXIS_Z]);
            els_ramp_engage(&s_ramp[AXIS_X]);
            s_state = s_held_state;
        }
        break;

    case CMD_RESET_FAULT:
        // Refused while the E-stop is still pressed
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
    s_jog_ramp.phase = JOG_RAMP_IDLE;
    memset(s_engine, 0, sizeof(s_engine));
    travel_init();

    for (int i = 0; i < AXIS_COUNT; i++) {
        uint32_t min_d, max_d, delta;
        switch (i) {
        case AXIS_Z:
            min_d = cfg->z_ramp_min_delay; max_d = cfg->z_ramp_max_delay;
            delta = cfg->z_ramp_delta; break;
        case AXIS_X:
            min_d = cfg->x_ramp_min_delay; max_d = cfg->x_ramp_max_delay;
            delta = cfg->x_ramp_delta; break;
        default: // AXIS_C
            min_d = cfg->c_ramp_min_delay; max_d = 2500000u;
            delta = cfg->c_ramp_delta; break;
        }
        els_ramp_init(&s_ramp[i], min_d, max_d, delta);
    }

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

    switch (s_state) {

    case ELS_STATE_THREADING_ARMED:
        // Detect reversal before index fires
        if (s_spindle_delta < 0 || spindle_index_fault()) {
            enter_fault(spindle_index_fault() ? ELS_FAULT_INDEX_LOST : ELS_FAULT_REVERSAL);
            break;
        }
        if (spindle_index_latched()) {
            spindle_index_latch_clear();
            els_engine_axis_reset(&s_engine[AXIS_Z]);
            s_state = ELS_STATE_THREADING_ENGAGED;
            // fall through to advance on this tick
        } else {
            break;
        }
        // fall through

    case ELS_STATE_THREADING_ENGAGED:
        if (spindle_index_fault()) {
            enter_fault(ELS_FAULT_INDEX_LOST);
            break;
        }
        if (s_spindle_delta < 0) {
            enter_fault(ELS_FAULT_REVERSAL);
            break;
        }
        advance_or_fault(AXIS_Z);
        break;

    case ELS_STATE_THREADING_HOLD:
        // Hold: no steps, spindle may be running
        if (!thread_resume_ready()) break;
        s_resume_pending = false;
        spindle_index_latch_clear();   // drop index faults from before the resume
        els_ramp_engage(&s_ramp[AXIS_Z]);
        s_state = ELS_STATE_THREADING_ENGAGED;
        advance_or_fault(AXIS_Z);
        break;

    case ELS_STATE_FEED_HOLD:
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

        uint32_t delay = els_ramp_step(&s_ramp[AXIS_C]);
        if (delay != UINT32_MAX) {
            stepper_push(AXIS_C, delay);
        }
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
    return s_state == ELS_STATE_THREADING_HOLD && s_resume_pending;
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
