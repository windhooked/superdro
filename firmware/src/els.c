#include "els.h"
#include "els_fsm.h"
#include "spindle.h"
#include "config.h"
#include "els_engine.h"
#include "pico/stdlib.h"
#include <string.h>

static float   s_pitch_mm    = 0.0f;
static uint8_t s_starts      = 1;     // multi-start settings for els_engage()
static uint8_t s_start_index = 0;
static bool    s_left_hand   = false;

void els_init(void) {
    s_pitch_mm    = 0.0f;
    s_starts      = 1;
    s_start_index = 0;
    s_left_hand   = false;
    els_fsm_init();
}

void __not_in_flash_func(els_update)(void) {
    els_fsm_step();
    els_fsm_publish_status(spindle_read_rpm());
}

bool els_set_pitch(float pitch_mm) {
    if (pitch_mm <= 0.0f) return false;
    if (els_fsm_get_state() != ELS_STATE_IDLE) return false;
    // Reject if worst-case step rate (at max RPM) would exceed hardware limit
    const machine_config_t *cfg = config_get_all();
    float max_steps_per_sec = pitch_mm * cfg->z_steps_per_mm
                              * (float)cfg->spindle_max_rpm / 60.0f;
    if (max_steps_per_sec > (float)cfg->z_max_step_rate) return false;
    if (pitch_mm != s_pitch_mm) {
        s_starts      = 1;      // a different thread
        s_start_index = 0;
    }
    s_pitch_mm = pitch_mm;
    return true;
}

float els_get_pitch(void) {
    return s_pitch_mm;
}

// Z steps per spindle count for a pitch, as an exact ratio. Worked out from the present
// settings every time, so that a changed belt, leadscrew or encoder always counts.
static bool thread_ratio(float pitch_mm, int64_t *num, int64_t *den) {
    const machine_config_t *cfg = config_get_all();
    int64_t pitch = (int64_t)(pitch_mm * 10000.0f + 0.5f);
    int64_t screw = (int64_t)(cfg->z_leadscrew_pitch_mm * 10000.0f + 0.5f);
    int64_t belt  = (int64_t)(cfg->z_belt_ratio * 100000.0f + 0.5f);
    *num = pitch * cfg->z_steps_per_rev * belt;
    *den = screw * cfg->spindle_counts_per_rev * 100000;
    return *num > 0 && *den > 0;
}

bool els_engage(void) {
    if (s_pitch_mm <= 0.0f) return false;
    if (els_fsm_get_state() != ELS_STATE_IDLE) return false;

    int64_t num, den;
    if (!thread_ratio(s_pitch_mm, &num, &den)) return false;
    return els_arm_threading(num, den, s_starts, s_start_index);
}

bool els_set_left_hand(bool left_hand) {
    if (els_fsm_get_state() != ELS_STATE_IDLE) return false;
    s_left_hand = left_hand;
    return true;
}

bool els_get_left_hand(void) {
    return s_left_hand;
}

void els_set_starts(uint8_t starts, uint8_t start_index) {
    s_starts      = starts ? starts : 1;
    s_start_index = start_index;
}

bool els_arm_pitch(float pitch_mm, uint8_t starts, uint8_t start_index) {
    if (!els_set_pitch(pitch_mm)) return false;
    els_set_starts(starts, start_index);
    return els_engage();
}

void els_disengage(void) {
    els_fsm_event(CMD_DISENGAGE, 0);
}

void els_feed_hold(void) {
    els_fsm_event(CMD_FEED_HOLD, 0);
}

void els_resume(void) {
    els_fsm_event(CMD_RESUME, 0);
}

els_state_t els_get_state(void) {
    return els_fsm_get_state();
}

int32_t els_get_error(void) {
    const els_status_t *s = els_fsm_status_read();
    return s ? s->z_backlog : 0;
}

bool els_arm_threading(int64_t ratio_num, int64_t ratio_den,
                       uint8_t starts, uint8_t start_index) {
    if (ratio_num <= 0 || ratio_den <= 0) return false;
    if (els_fsm_get_state() != ELS_STATE_IDLE) return false;

    // Slot 0 carries the ratio to Core 0. The rest of the table is not used.
    const uint16_t slot = 0;
    machine_config_t *cfg = config_get_mutable();
    cfg->thread_table[slot].pitch_mm  = s_pitch_mm;
    cfg->thread_table[slot].ratio_num = ratio_num;
    cfg->thread_table[slot].ratio_den = ratio_den;
    cfg->thread_table[slot].starts    = starts ? starts : 1;
    cfg->thread_table_count = 1;

    // Configure starts + offset before arming so CMD_ARM_THREADING reads them
    uint32_t starts_payload = ((uint32_t)(starts ? starts : 1u) << 8)
                              | (uint32_t)(start_index & 0xFFu);
    els_fsm_event(CMD_SET_STARTS, starts_payload);
    els_fsm_event(CMD_ARM_THREADING, slot | (s_left_hand ? ARM_LEFT_HAND : 0u));
    els_state_t st = els_fsm_get_state();
    return st == ELS_STATE_THREADING_ARMED || st == ELS_STATE_THREADING_ENGAGED;
}

bool els_start_feed(uint32_t feed_um_per_rev, uint8_t axes, int8_t direction) {
    if (axes < 1 || axes > 3 || direction == 0) return false;
    uint32_t payload = ((feed_um_per_rev & 0xFFFF) << 8) | axes
                     | (direction > 0 ? FEED_POSITIVE : 0u);
    els_fsm_event(CMD_START_FEED, payload);
    return els_fsm_get_state() != ELS_STATE_FAULT;
}

bool els_jog_start(stepper_axis_t axis, int8_t direction, uint32_t duration_ms) {
    if ((uint32_t)axis >= AXIS_COUNT || direction == 0) return false;
    if (duration_ms > ELS_JOG_MAX_MS) duration_ms = ELS_JOG_MAX_MS;
    bool forward = direction > 0;
    uint32_t payload = (duration_ms << 8) | ((uint32_t)axis << 4) | (forward ? 1u : 0u);
    els_fsm_event(CMD_JOG_START, payload);
    return els_fsm_jogging(axis, forward);
}

void els_jog_stop(stepper_axis_t axis) {
    (void)axis;
    els_fsm_event(CMD_JOG_STOP, 0);
}

bool els_index_to(uint16_t angle_tenths) {
    els_fsm_event(CMD_INDEX_TO, (uint32_t)angle_tenths);
    return els_fsm_get_state() != ELS_STATE_FAULT;
}

bool els_reset_fault(void) {
    els_fsm_event(CMD_RESET_FAULT, 0);
    return els_fsm_get_state() != ELS_STATE_FAULT;
}

void els_button_engage(void) {
    if (els_fsm_get_state() == ELS_STATE_IDLE) els_engage();
    else els_disengage();
}

void els_button_feed_hold(void) {
    els_state_t st = els_fsm_get_state();
    bool held = (st == ELS_STATE_THREADING_HOLD && !els_fsm_resume_pending()) ||
                st == ELS_STATE_FEED_HOLD;
    if (held) els_resume();
    else els_feed_hold();
}

const els_status_t *els_status_read(void) {
    return els_fsm_status_read();
}
