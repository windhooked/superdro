#include "cycle.h"
#include <math.h>
#include <string.h>
#include "config.h"
#include "els.h"
#include "els_slave.h"
#include "encoder.h"
#include "mover.h"
#include "stepper.h"
#include "travel.h"
#include "pico/stdlib.h"

#define FASTEST          1e9f        // rapids: the axis limits decide
#define SETTLE_US        300000u     // time for the scale to agree after a move
#define SPINDLE_LOST_US  2000000u    // stopped this long in a cut: hold
#define SCREEN_LOST_US   2000000u
#define CLEAR_OF_STOCK   1000        // um outside the workpiece, for a retract
#define X_SLIP_CUT       25          // um on the radius that X may creep in by hand
#define X_SLIP_CLEAR     50
#define READOUT          1           // um: the screen rounds, and must not promise too much
#define MOVED            200         // um an axis may have moved since the check
#define THREAD_MARGIN    (STEPPER_FIFO_DEPTH + 2)

// ---- The program: written by Core 1 while nothing runs, then only read ----

static cycle_head_t  s_head;
static cycle_block_t s_blocks[CYCLE_MAX_BLOCKS];
static bool          s_have[CYCLE_MAX_BLOCKS];
static bool          s_loading;
static bool          s_x_driven;            // the program moves X with the motor
static int32_t       s_checked_um[2];       // where the axes were at the check
static float         s_rpm_min, s_rpm_max;
static int64_t       s_thread_num, s_thread_den;

// ---- The run: Core 0 ----

typedef enum {
    P_NEXT,        // at rest between blocks
    P_SLACK,       // taking up backlash
    P_MOVE,
    P_SETTLE,      // comparing scale and motor
    P_ARMED, P_THREAD, P_THREAD_HELD,
    P_PULL,        // X leaves the thread while Z stays in step
    P_BRAKE,
    P_DWELL,
    P_WAIT,
} phase_t;

static volatile phase_t s_phase;
static volatile int32_t s_index;
static volatile cycle_wait_t s_wait;
static volatile cycle_hold_t s_hold;
static volatile bool    s_pause = true;
static volatile int32_t s_done_id;
static volatile int32_t s_off_um[2];
static const char *volatile s_refused;       // answer to the last command

static bool     s_ending;                    // the operator stopped it
static bool     s_leaving;                   // moving clear after that
static bool     s_redo;                      // a thread was left early: cut the pass again
static int32_t  s_pass_index, s_pass_z;      // where the present pass began
static int32_t  s_x_floor;                   // X by hand must stay outside this, um

static int32_t  s_pos[2];                    // steps in the coordinates of the readout
static int32_t  s_begin[2];                  // position where travel_begin() was called
static int8_t   s_last_dir[2];               // side the backlash is taken up on, 0 unknown
static bool     s_first[2];                  // the present move is the first of this axis
static int32_t  s_raw0[2], s_um0[2];         // scale at the start
static float    s_um_per_count[2], s_steps_per_um[2];

static mover_t        s_mover;
static mover_limits_t s_limits;
static float    s_feed;                      // steps of the leading axis per count, 0: rapid
static int32_t  s_goal[2];                   // of the move after the slack
static struct { stepper_axis_t axis; int32_t to; } s_extra[2];   // moves before the next block
static int      s_extras;
static bool     s_block_move;                // the present move belongs to a block
static int32_t  s_thread_from;
static int32_t  s_turned;                    // dwell, counts
static uint32_t s_since_us, s_spindle_us;

static volatile uint32_t s_alive_us;

// ---- Loading (Core 1) ----

const char *cycle_begin(const cycle_head_t *h) {
    els_state_t st = els_fsm_get_state();
    if (st == ELS_STATE_CYCLE_READY) {
        els_fsm_event(CMD_CYCLE_STOP, 0);     // changed: has to be checked again
        st = els_fsm_get_state();
    }
    if (st == ELS_STATE_FAULT) return "reset the alarm first";
    if (st != ELS_STATE_IDLE) return "stop the present motion first";
    s_loading = false;
    if (h->id <= 0 || h->n < 1 || h->n > CYCLE_MAX_BLOCKS) return "bad id or number of blocks";
    if (h->box[0] >= h->box[1] || h->box[2] >= h->box[3]) return "bad box";
    if (h->starts < 1) return "bad number of starts";
    s_head = *h;
    s_done_id = 0;
    memset(s_have, 0, sizeof(s_have));
    s_loading = true;
    return NULL;
}

const char *cycle_add(int32_t i, const cycle_block_t *b) {
    if (!s_loading) return "begin first";
    if (i < 0 || i >= s_head.n) return "block number out of range";
    s_blocks[i] = *b;
    s_have[i]   = true;
    return NULL;
}

static bool inside_travel(stepper_axis_t axis, int32_t um) {
    const machine_config_t *cfg = config_get_all();
    float pos = axis == AXIS_Z ? z_axis_read().position_mm : x_axis_read().position_mm;
    float mach = (float)um / 1000.0f - pos + travel_position_mm(axis);
    float min = axis == AXIS_Z ? cfg->z_travel_min_mm : cfg->x_travel_min_mm;
    float max = axis == AXIS_Z ? cfg->z_travel_max_mm : cfg->x_travel_max_mm;
    return mach >= min + 0.05f && mach <= max - 0.05f;
}

static const char *check_x(int32_t x) {
    if (x < s_head.box[0] || x > s_head.box[1]) return "outside the space for this operation";
    return inside_travel(AXIS_X, x) ? NULL : "outside the X travel limits";
}

static const char *check_z(int32_t z) {
    if (z < s_head.box[2] || z > s_head.box[3]) return "outside the space for this operation";
    return inside_travel(AXIS_Z, z) ? NULL : "outside the Z travel limits";
}

static const char *check_blocks(float rpm_max, int32_t *block) {
    const machine_config_t *cfg = config_get_all();
    const float turns = rpm_max / 60.0f;                      // per second, at most
    const int32_t sx = s_head.stock[0], sz = s_head.stock[1];
    int32_t x = (int32_t)lroundf(x_axis_read().position_mm * 1000.0f);
    int32_t z = (int32_t)lroundf(z_axis_read().position_mm * 1000.0f);
    bool by_hand = false, cuts = false;
    s_checked_um[AXIS_X] = x;
    s_checked_um[AXIS_Z] = z;

    s_x_driven = false;
    for (int32_t i = 0; i < s_head.n; i++) {
        const cycle_block_t *b = &s_blocks[i];
        const char *why = NULL;
        *block = i;
        if (!s_have[i]) return "block missing";
        switch (b->type) {
        case BLOCK_RAPID_X:
            s_x_driven = true;
            if ((why = check_x(b->x))) return why;
            if (b->x < x && b->x < sx && z < sz) return "rapid move into the workpiece";
            x = b->x;
            break;
        case BLOCK_RAPID_Z:
            if ((why = check_z(b->z))) return why;
            if (x < sx && (z < sz || b->z < sz)) return "rapid move into the workpiece";
            z = b->z;
            break;
        case BLOCK_CUT: {
            if ((why = check_x(b->x)) || (why = check_z(b->z))) return why;
            if (b->a < 1 || b->a > 5000) return "bad feed";
            if (b->x != x) s_x_driven = true;
            float dx = fabsf((float)(b->x - x)), dz = fabsf((float)(b->z - z));
            float len = sqrtf(dx * dx + dz * dz), v = (float)b->a / 1000.0f * turns;
            if (len > 0.0f && (v * dz / len > 0.95f * cfg->z_max_speed_mm_s ||
                               v * dx / len > 0.95f * cfg->x_max_speed_mm_s))
                return "feed too fast at this spindle speed";
            x = b->x;
            z = b->z;
            cuts = true;
            break;
        }
        case BLOCK_THREAD: {
            float pitch = (float)s_head.pitch / 10000.0f, v = pitch * turns;
            float a = cfg->z_accel_mm_s2;
            if (s_head.pitch < 1000 || b->start >= s_head.starts) return "bad thread";
            if (cfg->spindle_counts_per_rev % s_head.starts != 0)
                return "the encoder cannot divide a turn into that many starts";
            if (!els_thread_ratio(pitch, &s_thread_num, &s_thread_den)) return "bad thread";
            if (s_head.left_hand ? b->z <= z : b->z >= z) return "thread runs the wrong way";
            if (v > 0.9f * cfg->z_max_speed_mm_s) return "thread too fast at this spindle speed";
            // It has to be in step before it reaches the workpiece
            float run_in = 3.0f * v * v / a;
            if (!s_head.left_hand && (float)(z - sz) < run_in * 1000.0f)
                return "too little room to catch up with the spindle before the thread";
            float over = 0.0f;
            if (b->a > 0) {           // Z goes on while X pulls out, then slows down
                s_x_driven = true;
                float pull = (float)b->a / 1000.0f, ax = cfg->x_accel_mm_s2, vx = cfg->x_max_speed_mm_s;
                float t = pull < vx * vx / ax ? 2.0f * sqrtf(pull / ax) : pull / vx + vx / ax;
                over = v * (t + 0.02f) + v * v / (2.0f * a);
                x += b->a;
            }
            int32_t end = b->z + (int32_t)(1000.0f * (s_head.left_hand ? over : -over));
            if (b->a > 0 && (why = check_x(x))) return why;
            if ((why = check_z(end)))
                return b->a > 0 ? "too little room to stop after the thread" : why;
            z = end;
            cuts = true;
            break;
        }
        case BLOCK_DWELL:
            if (b->a < 1 || b->a > 100) return "bad dwell";
            break;
        case BLOCK_WAIT:
            if (b->a < CYCLE_WAIT_PASS || b->a > CYCLE_WAIT_PART) return "bad wait";
            break;
        case BLOCK_DIAL:
        case BLOCK_CLEAR:
            by_hand = true;
            if (b->type == BLOCK_DIAL) cuts = true;     // facing: the hand on the wheel cuts
            x = b->x;
            if (b->type == BLOCK_DIAL && (b->a < 5 || b->a > 200)) return "bad tolerance";
            if ((why = check_x(x))) return why;
            break;
        default:
            return "unknown block";
        }
    }
    *block = -1;
    if (!cuts) return "nothing to cut";
    if (s_x_driven && by_hand) return "X is moved both by hand and by motor";
    if (s_x_driven && !cfg->x_motor) return "needs a motor on X";
    return NULL;
}

const char *cycle_check(float rpm_min, float rpm_max, int32_t *block) {
    *block = -1;
    if (!s_loading) return "begin first";
    if (els_fsm_get_state() != ELS_STATE_IDLE) return "stop the present motion first";
    if (!travel_homed(AXIS_Z) || !travel_homed(AXIS_X)) return "set the machine zero of Z and X first";
    if (!(rpm_min > 0.0f) || !(rpm_max >= rpm_min) ||
        rpm_max > (float)config_get_all()->spindle_max_rpm) return "bad spindle speed";
    const char *why = check_blocks(rpm_max, block);
    if (why) return why;
    s_rpm_min = rpm_min;
    s_rpm_max = rpm_max;
    s_loading = false;
    cycle_alive();
    els_fsm_event(CMD_CYCLE_READY, 0);
    return els_fsm_get_state() == ELS_STATE_CYCLE_READY ? NULL : "stop the present motion first";
}

static const char *ask(els_cmd_opcode_t op) {
    s_refused = "no cycle is loaded";
    els_fsm_event(op, 0);
    return s_refused;
}
const char *cycle_start(void)       { cycle_alive(); return ask(CMD_CYCLE_START); }
const char *cycle_repeat(void)      { cycle_alive(); return ask(CMD_CYCLE_REPEAT); }
void        cycle_stop(void)        { els_fsm_event(CMD_CYCLE_STOP, 0); }
void        cycle_set_pause(bool on) { s_pause = on; }
void        cycle_alive(void)       { s_alive_us = time_us_32(); }

void cycle_watch(void) {
    if (els_fsm_get_state() == ELS_STATE_CYCLE_RUN && time_us_32() - s_alive_us > SCREEN_LOST_US)
        els_fsm_event(CMD_FEED_HOLD, CYCLE_HOLD_SCREEN);
}

void cycle_status(cycle_status_t *out) {
    *out = (cycle_status_t){
        .id = s_head.id, .block = s_index, .n = s_head.n, .wait = s_wait, .hold = s_hold,
        .pause = s_pause, .done_id = s_done_id, .off_z = s_off_um[AXIS_Z], .off_x = s_off_um[AXIS_X],
    };
}

// ---- Running (Core 0) ----

void cycle_init(void) {
    s_phase = P_NEXT;
    s_index = 0;
    s_wait  = CYCLE_WAIT_NONE;
    s_hold  = CYCLE_HOLD_NONE;
    s_loading = false;
    s_done_id = 0;
    s_pause   = true;
    s_head.id = 0;
}

void __not_in_flash_func(cycle_abort)(void) {
    s_phase = P_NEXT;
    s_wait  = CYCLE_WAIT_NONE;
    s_hold  = CYCLE_HOLD_NONE;
}

static inline int32_t __not_in_flash_func(raw)(int a) { return a == AXIS_Z ? z_axis_raw() : x_axis_raw(); }

static int32_t __not_in_flash_func(measured_um)(int a) {
    float moved = (float)(raw(a) - s_raw0[a]) * s_um_per_count[a];
    return s_um0[a] + (int32_t)(moved < 0.0f ? moved - 0.5f : moved + 0.5f);
}

static int32_t __not_in_flash_func(to_steps)(int a, int32_t um) {
    float s = (float)um * s_steps_per_um[a];
    return (int32_t)(s < 0.0f ? s - 0.5f : s + 0.5f);
}

static bool __not_in_flash_func(spindle_ok)(void) {
    float rpm = els_spindle_forward_rate() * 60.0f / (float)config_get_all()->spindle_counts_per_rev;
    return rpm >= 0.95f * s_rpm_min && rpm <= 1.05f * s_rpm_max;
}

static inline bool __not_in_flash_func(skipped)(const cycle_block_t *b) {
    return b->type == BLOCK_WAIT && b->optional && !s_pause;
}

// Whether the tool would cut before the operator is asked again
static bool __not_in_flash_func(cuts_next)(int32_t i) {
    for (; i < s_head.n; i++) {
        const cycle_block_t *b = &s_blocks[i];
        if (b->type == BLOCK_CUT || b->type == BLOCK_THREAD) return true;
        if (b->type == BLOCK_DIAL || b->type == BLOCK_CLEAR) return false;
        if (b->type == BLOCK_WAIT && !skipped(b)) return false;
    }
    return false;
}

static void __not_in_flash_func(mark_pass)(int32_t index) {
    s_pass_index = index;
    s_pass_z     = s_pos[AXIS_Z];
}

static void __not_in_flash_func(start_run)(void) {
    const machine_config_t *cfg = config_get_all();
    axis_position_t at[2];
    at[AXIS_Z] = z_axis_read();
    at[AXIS_X] = x_axis_read();
    for (int a = 0; a < 2; a++) {
        s_um_per_count[a] = 1000.0f * (a == AXIS_Z ? cfg->z_scale_resolution_mm : cfg->x_scale_resolution_mm);
        s_steps_per_um[a] = (a == AXIS_Z ? cfg->z_steps_per_mm : cfg->x_steps_per_mm) / 1000.0f;
        s_raw0[a] = raw(a);
        float um = at[a].position_mm * 1000.0f;
        s_um0[a] = (int32_t)(um < 0.0f ? um - 0.5f : um + 0.5f);
        s_pos[a] = to_steps(a, s_um0[a]);
        s_last_dir[a] = 0;
        s_off_um[a] = 0;
        els_axis_limits((stepper_axis_t)a, &s_limits.rate[a], &s_limits.accel[a]);
    }
    s_index = 0;
    mark_pass(0);
    s_extras = 0;
    s_ending = s_redo = s_leaving = false;
    s_x_floor = INT32_MIN;
    s_phase = P_NEXT;
    stepper_enable(AXIS_Z, true);
    if (s_x_driven) stepper_enable(AXIS_X, true);
}

// Away from the workpiece, then to where the present pass began
static void __not_in_flash_func(back_to_pass)(void) {
    s_extras = 0;
    if (s_x_driven) {
        int32_t clear = to_steps(AXIS_X, s_head.stock[0] + CLEAR_OF_STOCK);
        int32_t most  = to_steps(AXIS_X, s_head.box[1]);
        if (clear > most) clear = most;
        if (s_pos[AXIS_X] < clear) {
            s_extra[s_extras].axis = AXIS_X;
            s_extra[s_extras++].to = clear;
        }
    }
    if (!s_ending) {
        s_extra[s_extras].axis = AXIS_Z;
        s_extra[s_extras++].to = s_pass_z;
        s_index = s_pass_index;
    }
}

static bool __not_in_flash_func(has_moved)(void) {
    for (int a = 0; a < 2; a++) {
        const axis_position_t at = a == AXIS_Z ? z_axis_read() : x_axis_read();
        float off = at.position_mm * 1000.0f - (float)s_checked_um[a];
        // Unless the operator is asked for X before anything else
        if (a == AXIS_X && s_blocks[0].type == BLOCK_CLEAR) continue;
        if (off > MOVED || off < -MOVED) return true;
    }
    return false;
}

static els_state_t __not_in_flash_func(start_or_continue)(els_state_t state) {
    s_refused = NULL;
    int32_t from = 0;
    if (time_us_32() - s_alive_us > SCREEN_LOST_US) {
        s_refused = "the screen is not connected";
        return state;
    }
    if (state == ELS_STATE_CYCLE_READY && has_moved()) {
        s_refused = "the tool has moved since the check: check again";
        return state;
    }
    if (state == ELS_STATE_CYCLE_HOLD && s_redo && s_phase != P_NEXT) {
        s_refused = "still stopping";
        return state;
    }
    if (state == ELS_STATE_CYCLE_WAIT) {
        const cycle_block_t *b = &s_blocks[s_index];
        int32_t x = measured_um(AXIS_X);
        if (b->type == BLOCK_DIAL && (x > b->x + b->a + READOUT || x < b->x - b->a - READOUT)) {
            s_refused = "X is not at the position asked for";
            return state;
        }
        if (b->type == BLOCK_CLEAR && x < b->x - READOUT) {
            s_refused = "move the tool clear first";
            return state;
        }
        if (b->type == BLOCK_WAIT && x < s_x_floor) {
            s_refused = "X has moved toward the workpiece";
            return state;
        }
        from = s_index + 1;
    } else if (state == ELS_STATE_CYCLE_HOLD) {
        if (measured_um(AXIS_X) < s_x_floor) {
            s_refused = "X has moved toward the workpiece";
            return state;
        }
        from = s_redo ? s_pass_index : s_index;
    }
    bool cutting = state == ELS_STATE_CYCLE_HOLD && s_phase != P_NEXT && (s_feed > 0.0f || s_phase == P_THREAD_HELD);
    if ((cutting || cuts_next(from)) && !spindle_ok()) {
        s_refused = "the spindle must turn forward at the speed that was checked";
        return state;
    }

    s_spindle_us = time_us_32();
    if (state == ELS_STATE_CYCLE_READY) {
        start_run();
    } else if (state == ELS_STATE_CYCLE_WAIT) {
        const cycle_block_t *b = &s_blocks[s_index];
        if (b->type == BLOCK_DIAL)  s_x_floor = b->x - b->a - X_SLIP_CUT;
        if (b->type == BLOCK_CLEAR) s_x_floor = b->x - X_SLIP_CLEAR;
        if (b->type == BLOCK_DIAL)  mark_pass(s_index);
        if (b->type == BLOCK_WAIT)  mark_pass(s_index + 1);
        s_wait = CYCLE_WAIT_NONE;
        s_index++;
        s_phase = P_NEXT;
    } else if (s_redo) {
        s_redo = false;
        back_to_pass();
    } else if (s_hold == CYCLE_HOLD_POSITION) {
        // The operator has seen the difference: go on from where the scales say it is
        for (int a = 0; a < (s_x_driven ? 2 : 1); a++) s_pos[a] = to_steps(a, measured_um(a));
    }
    s_hold = CYCLE_HOLD_NONE;
    return ELS_STATE_CYCLE_RUN;
}

static els_state_t __not_in_flash_func(repeat)(els_state_t state) {
    // With X by hand nobody knows where the tool will be, so Z must not have to move
    if (state != ELS_STATE_CYCLE_WAIT || (!s_x_driven && s_pos[AXIS_Z] != s_pass_z)) {
        s_refused = "there is no pass to repeat now";
        return state;
    }
    if (cuts_next(s_pass_index) && !spindle_ok()) {
        s_refused = "the spindle must turn forward at the speed that was checked";
        return state;
    }
    s_refused = NULL;
    s_wait  = CYCLE_WAIT_NONE;
    s_phase = P_NEXT;
    if (s_blocks[s_pass_index].type == BLOCK_DIAL) s_x_floor = INT32_MIN;   // asked for next
    back_to_pass();
    return ELS_STATE_CYCLE_RUN;
}

static void __not_in_flash_func(pull_out)(void) {
    int32_t um = s_blocks[s_index].a;
    s_begin[AXIS_X] = s_pos[AXIS_X];
    travel_begin(AXIS_X);
    mover_start(&s_mover, 0, to_steps(AXIS_X, um), &s_limits);
    s_last_dir[AXIS_X] = 1;
    s_phase = P_PULL;
}

static els_state_t __not_in_flash_func(hold)(els_state_t state, cycle_hold_t why) {
    if (state != ELS_STATE_CYCLE_RUN) return state;
    s_hold = why;
    if (s_phase == P_ARMED || s_phase == P_DWELL) {
        s_phase = P_NEXT;                    // nothing cut yet: begin the block again
    } else if (s_phase == P_THREAD) {
        if (s_blocks[s_index].a > 0) {
            s_redo = true;
            pull_out();
        } else {
            els_thread_hold();
            s_phase = P_THREAD_HELD;
        }
    }
    // Any other move slows down in cycle_step(), or is over anyway
    return ELS_STATE_CYCLE_HOLD;
}

static els_state_t __not_in_flash_func(finish)(void) {
    stepper_enable(AXIS_Z, false);
    stepper_enable(AXIS_X, false);
    cycle_abort();
    return ELS_STATE_IDLE;
}

static els_state_t __not_in_flash_func(end)(els_state_t state) {
    if (state == ELS_STATE_CYCLE_READY) {
        cycle_abort();
        return ELS_STATE_IDLE;
    }
    if (state == ELS_STATE_CYCLE_STOP) return state;
    s_ending  = true;
    s_leaving = false;
    s_redo   = false;
    s_wait   = CYCLE_WAIT_NONE;
    s_hold   = CYCLE_HOLD_NONE;
    s_extras = 0;
    if (s_phase == P_THREAD) {
        if (s_blocks[s_index].a > 0) pull_out();
        else { els_thread_brake(); s_phase = P_BRAKE; }
    } else if (s_phase == P_THREAD_HELD) {
        s_phase = P_BRAKE;
    } else if (s_phase == P_ARMED || s_phase == P_DWELL || s_phase == P_WAIT || s_phase == P_SETTLE) {
        s_phase = P_NEXT;
    }
    if (s_phase == P_NEXT) back_to_pass();
    return ELS_STATE_CYCLE_STOP;
}

els_state_t __not_in_flash_func(cycle_command)(els_cmd_opcode_t op, uint32_t payload, els_state_t state) {
    switch (op) {
    case CMD_CYCLE_READY:
        return state == ELS_STATE_IDLE ? ELS_STATE_CYCLE_READY : state;
    case CMD_CYCLE_START:
        if (state == ELS_STATE_CYCLE_READY || state == ELS_STATE_CYCLE_WAIT || state == ELS_STATE_CYCLE_HOLD)
            return start_or_continue(state);
        if (cycle_state(state)) s_refused = "already running";
        return state;
    case CMD_RESUME:
        return state == ELS_STATE_CYCLE_HOLD ? start_or_continue(state) : state;
    case CMD_CYCLE_REPEAT:
        return cycle_state(state) ? repeat(state) : state;
    case CMD_FEED_HOLD:
        return hold(state, payload ? (cycle_hold_t)payload : CYCLE_HOLD_OPERATOR);
    case CMD_CYCLE_STOP:
    case CMD_DISENGAGE:
        return cycle_state(state) ? end(state) : state;
    default:
        return state;
    }
}

// ---- Moves ----

static void __not_in_flash_func(begin_main_move)(void) {
    int32_t dz = s_goal[AXIS_Z] - s_pos[AXIS_Z], dx = s_goal[AXIS_X] - s_pos[AXIS_X];
    for (int a = 0; a < 2; a++) {
        s_begin[a] = s_pos[a];
        travel_begin((stepper_axis_t)a);
    }
    mover_start(&s_mover, dz, dx, &s_limits);
    s_first[AXIS_Z] = dz && s_last_dir[AXIS_Z] == 0;
    s_first[AXIS_X] = dx && s_last_dir[AXIS_X] == 0;
    if (dz) s_last_dir[AXIS_Z] = dz > 0 ? 1 : -1;
    if (dx) s_last_dir[AXIS_X] = dx > 0 ? 1 : -1;
    s_phase = P_MOVE;
}

// A reversed axis first takes up its backlash, which moves the motor but not the slide
static bool __not_in_flash_func(take_up_slack)(stepper_axis_t a, int32_t distance) {
    int8_t dir = distance > 0 ? 1 : -1;
    if (distance == 0 || s_last_dir[a] == 0 || s_last_dir[a] == dir) return false;
    const machine_config_t *cfg = config_get_all();
    float mm = a == AXIS_Z ? cfg->z_backlash_mm : cfg->x_backlash_mm;
    int32_t steps = (int32_t)(mm * 1000.0f * s_steps_per_um[a] + 0.5f);
    s_last_dir[a] = dir;
    if (steps <= 0) return false;
    mover_start(&s_mover, a == AXIS_Z ? dir * steps : 0, a == AXIS_X ? dir * steps : 0, &s_limits);
    s_phase = P_SLACK;
    return true;
}

static void __not_in_flash_func(next_leg)(void) {
    if (take_up_slack(AXIS_Z, s_goal[AXIS_Z] - s_pos[AXIS_Z])) return;
    if (take_up_slack(AXIS_X, s_goal[AXIS_X] - s_pos[AXIS_X])) return;
    begin_main_move();
}

static void __not_in_flash_func(move_to)(int32_t z, int32_t x, float feed, bool of_block) {
    s_goal[AXIS_Z] = z;
    s_goal[AXIS_X] = x;
    s_feed = feed;
    s_block_move = of_block;
    next_leg();
}

static els_fault_code_t __not_in_flash_func(guard_travel)(void) {
    for (int a = 0; a < (s_x_driven ? 2 : 1); a++) {
        int32_t moved = s_pos[a] - s_begin[a];
        if (!travel_scale_ok((stepper_axis_t)a, moved)) return ELS_FAULT_SCALE_MISMATCH;
        if (travel_room((stepper_axis_t)a, moved, s_last_dir[a] > 0) < 0) return ELS_FAULT_SOFT_LIMIT;
    }
    return ELS_FAULT_NONE;
}

static void __not_in_flash_func(begin_thread)(els_fault_code_t *fault) {
    const cycle_block_t *b = &s_blocks[s_index];
    uint32_t cpr = config_get_all()->spindle_counts_per_rev;
    s_feed = 0.0f;
    s_thread_from = s_pos[AXIS_Z];
    if (!els_thread_begin(s_thread_num, s_thread_den, s_head.left_hand, cpr / s_head.starts * b->start)) {
        *fault = ELS_FAULT_BAD_RATIO;
        return;
    }
    s_last_dir[AXIS_Z] = s_head.left_hand ? 1 : -1;
    s_phase = P_ARMED;
}

static els_state_t __not_in_flash_func(begin_block)(els_state_t state, els_fault_code_t *fault) {
    const cycle_block_t *b = &s_blocks[s_index];
    uint32_t now = time_us_32();
    switch (b->type) {
    case BLOCK_RAPID_X:
        move_to(s_pos[AXIS_Z], to_steps(AXIS_X, b->x), 0.0f, true);
        break;
    case BLOCK_RAPID_Z:
        move_to(to_steps(AXIS_Z, b->z), s_pos[AXIS_X], 0.0f, true);
        break;
    case BLOCK_CUT: {
        if (!spindle_ok()) return hold(state, CYCLE_HOLD_SPINDLE);
        s_spindle_us = now;
        int32_t z = to_steps(AXIS_Z, b->z), x = s_x_driven ? to_steps(AXIS_X, b->x) : s_pos[AXIS_X];
        float nz = (float)(z - s_pos[AXIS_Z]), nx = (float)(x - s_pos[AXIS_X]);
        float dz = nz / s_steps_per_um[AXIS_Z], dx = nx / s_steps_per_um[AXIS_X];
        float um = sqrtf(dz * dz + dx * dx);
        if (nz < 0.0f) nz = -nz;
        if (nx < 0.0f) nx = -nx;
        float steps = nz > nx ? nz : nx;
        if (steps < 1.0f) { s_index++; break; }
        move_to(z, x, (float)b->a * steps / um / (float)config_get_all()->spindle_counts_per_rev, true);
        break;
    }
    case BLOCK_THREAD: {
        if (!spindle_ok()) return hold(state, CYCLE_HOLD_SPINDLE);
        s_spindle_us = now;
        // Backlash is taken up before waiting for the index
        s_goal[AXIS_Z] = s_pos[AXIS_Z];
        s_goal[AXIS_X] = s_pos[AXIS_X];
        s_feed = 0.0f;
        s_block_move = true;
        if (!take_up_slack(AXIS_Z, s_head.left_hand ? 1 : -1)) begin_thread(fault);
        break;
    }
    case BLOCK_DWELL:
        s_turned = 0;
        s_spindle_us = now;
        s_phase = P_DWELL;
        break;
    default:                                     // the three kinds of waiting
        if (skipped(b)) {
            mark_pass(s_index + 1);
            s_index++;
            break;
        }
        s_wait = b->type == BLOCK_DIAL ? CYCLE_WAIT_DIAL : b->type == BLOCK_CLEAR ? CYCLE_WAIT_CLEAR
                                                                                 : (cycle_wait_t)b->a;
        s_phase = P_WAIT;
        return ELS_STATE_CYCLE_WAIT;
    }
    return state;
}

static els_state_t __not_in_flash_func(settle)(els_state_t state) {
    bool agree = true;
    float tolerance = config_get_all()->position_tolerance_mm * 1000.0f;
    for (int a = 0; a < (s_x_driven ? 2 : 1); a++) {
        if (s_last_dir[a] == 0) continue;            // has not moved yet
        float off = (float)(to_steps(a, measured_um(a)) - s_pos[a]) / s_steps_per_um[a];
        s_off_um[a] = (int32_t)off;
        if (off > tolerance || off < -tolerance) agree = false;
    }
    if (!agree && time_us_32() - s_since_us < SETTLE_US) return state;
    // Until an axis has moved once nobody knows which side its backlash is on. That move
    // may have come up short by as much: make the rest of it
    bool again = false;
    const float slack[2] = { config_get_all()->z_backlash_mm, config_get_all()->x_backlash_mm };
    for (int a = 0; a < 2 && !agree; a++) {
        float most = slack[a] * 1000.0f + tolerance;
        if (s_first[a] && slack[a] > 0.0f && s_off_um[a] < most && s_off_um[a] > -most) {
            s_pos[a] = to_steps(a, measured_um(a));
            again = true;
        }
    }
    if (again) {
        begin_main_move();
        return state;
    }
    if (s_block_move) s_index++;
    s_phase = P_NEXT;
    if (s_ending) back_to_pass();
    return agree ? state : hold(state, CYCLE_HOLD_POSITION);
}

static void __not_in_flash_func(begin_settle)(void) {
    s_since_us = time_us_32();
    s_phase = P_SETTLE;
}

els_state_t __not_in_flash_func(cycle_step)(els_state_t state, els_fault_code_t *fault) {
    uint32_t now = time_us_32();
    bool held = state == ELS_STATE_CYCLE_HOLD;
    if (state == ELS_STATE_CYCLE_READY) return state;

    if (state == ELS_STATE_CYCLE_RUN && measured_um(AXIS_X) < s_x_floor) {
        state = hold(state, CYCLE_HOLD_X_MOVED);
        held = true;
    }
    // A cut waits for a spindle that stops, but not for ever
    if (els_spindle_forward_rate() > 0.0f) s_spindle_us = now;
    bool cutting = (s_phase == P_MOVE && s_feed > 0.0f) || s_phase == P_THREAD || s_phase == P_ARMED || s_phase == P_DWELL;
    if (state == ELS_STATE_CYCLE_RUN && cutting && now - s_spindle_us > SPINDLE_LOST_US) {
        state = hold(state, CYCLE_HOLD_SPINDLE);
        held = true;
    }

    switch (s_phase) {
    case P_NEXT:
        if (held) break;
        if (s_extras > 0) {
            stepper_axis_t a = s_extra[0].axis;
            int32_t to = s_extra[0].to;
            s_extra[0] = s_extra[1];
            s_extras--;
            s_leaving = s_ending;
            move_to(a == AXIS_Z ? to : s_pos[AXIS_Z], a == AXIS_X ? to : s_pos[AXIS_X], 0.0f, false);
            break;
        }
        if (s_ending) return finish();
        if (s_index >= s_head.n) {
            s_done_id = s_head.id;
            return finish();
        }
        return begin_block(state, fault);

    case P_SLACK: {
        int32_t uncounted[2] = {0, 0};
        if (mover_step(&s_mover, uncounted, FASTEST, false) != MOVER_DONE) break;
        if (s_block_move && s_blocks[s_index].type == BLOCK_THREAD && !s_ending) {
            begin_thread(fault);
            break;
        }
        if (s_ending && !s_leaving) { s_phase = P_NEXT; back_to_pass(); break; }
        next_leg();
        break;
    }

    case P_MOVE: {
        float want = s_feed > 0.0f ? els_spindle_forward_rate() * s_feed : FASTEST;
        bool leave = s_ending && !s_leaving;
        mover_result_t r = mover_step(&s_mover, s_pos, want, held || leave);
        if ((*fault = guard_travel()) != ELS_FAULT_NONE) break;
        if (r == MOVER_DONE) begin_settle();
        else if (r == MOVER_STOPPED && leave) { s_phase = P_NEXT; back_to_pass(); }
        break;
    }

    case P_SETTLE:
        return settle(state);

    case P_ARMED: {
        bool engaged = false;
        *fault = els_thread_wait(&engaged);
        if (!engaged) break;
        s_phase = P_THREAD;
        *fault  = els_thread_follow();
        break;
    }

    case P_THREAD: {
        const cycle_block_t *b = &s_blocks[s_index];
        s_pos[AXIS_Z] = s_thread_from + els_thread_position();
        int32_t left = to_steps(AXIS_Z, b->z) - s_pos[AXIS_Z];
        if (!s_head.left_hand) left = -left;
        if (b->a > 0 && left <= 0) {
            pull_out();
        } else if (b->a == 0 && (float)(left - THREAD_MARGIN) <= els_thread_stopping_steps()) {
            els_thread_brake();
            s_phase = P_BRAKE;
            break;
        }
        *fault = els_thread_follow();
        break;
    }

    case P_THREAD_HELD:
        s_pos[AXIS_Z] = s_thread_from + els_thread_position();
        if (els_thread_resume_ready(!held)) s_phase = P_THREAD;
        break;

    case P_PULL:
        if ((*fault = els_thread_follow()) != ELS_FAULT_NONE) break;
        if (mover_step(&s_mover, s_pos, FASTEST, false) != MOVER_DONE) break;
        els_thread_brake();
        s_phase = P_BRAKE;
        break;

    case P_BRAKE: {
        s_pos[AXIS_Z] = s_thread_from + els_thread_position();
        if (!els_thread_at_rest()) break;
        s_begin[AXIS_Z] = s_pos[AXIS_Z];
        travel_begin(AXIS_Z);
        if (s_ending || s_redo) {
            s_phase = P_NEXT;
            if (s_ending) back_to_pass();
            break;
        }
        // The last few steps, now that it is slow
        const cycle_block_t *b = &s_blocks[s_index];
        if (b->a == 0) move_to(to_steps(AXIS_Z, b->z), s_pos[AXIS_X], 0.0f, true);
        else { s_block_move = true; begin_settle(); }
        break;
    }

    case P_DWELL:
        s_turned += els_spindle_delta();
        if (s_turned >= s_blocks[s_index].a * (int32_t)config_get_all()->spindle_counts_per_rev) {
            s_index++;
            s_phase = P_NEXT;
        }
        break;

    case P_WAIT:
        break;
    }
    return state;
}
