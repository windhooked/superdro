#ifndef ELS_FSM_H
#define ELS_FSM_H

#include <stdint.h>
#include <stdbool.h>
#include "els_engine.h"  // for stepper_axis_t

typedef enum {
    ELS_STATE_IDLE              = 0,
    ELS_STATE_THREADING_ARMED   = 1,
    ELS_STATE_THREADING_ENGAGED = 2,
    ELS_STATE_THREADING_HOLD    = 3,   // also while waiting for the spindle angle to resume
    ELS_STATE_FEED_ENGAGED      = 4,
    ELS_STATE_JOG               = 5,
    ELS_STATE_TAPER_ENGAGED     = 6,
    ELS_STATE_INDEXING          = 7,
    ELS_STATE_FAULT             = 8,
    ELS_STATE_FEED_HOLD         = 9,   // feed or taper stopped by feed hold
    // Turning cycles, see cycle.h. Keep these together.
    ELS_STATE_CYCLE_READY       = 10,  // checked, not started
    ELS_STATE_CYCLE_RUN         = 11,
    ELS_STATE_CYCLE_WAIT        = 12,  // for the operator
    ELS_STATE_CYCLE_HOLD        = 13,
    ELS_STATE_CYCLE_STOP        = 14,  // stopped by the operator, moving clear
} els_state_t;

typedef enum {
    ELS_FAULT_NONE          = 0,
    ELS_FAULT_BACKLOG       = 1,
    ELS_FAULT_SOFT_LIMIT    = 2,
    ELS_FAULT_RATE_EXCEEDED = 3,
    ELS_FAULT_REVERSAL      = 4,
    ELS_FAULT_INDEX_LOST    = 5,
    ELS_FAULT_ESTOP         = 6,
    ELS_FAULT_BAD_RATIO     = 7,
    ELS_FAULT_MULTISTART_PPR = 8,
    ELS_FAULT_SCALE_MISMATCH = 9,   // scale does not follow the steps: limits unreliable
} els_fault_code_t;

#define ARM_LEFT_HAND 0x100u
#define FEED_POSITIVE 0x80u     // away from the chuck and the centre

// Inter-core command opcodes (packed into uint32: bits[31:24]=opcode, bits[23:0]=payload)
typedef enum {
    CMD_NOP           = 0x00,
    CMD_ARM_THREADING = 0x01, // payload: thread_table index[7:0] | ARM_LEFT_HAND
    CMD_START_FEED    = 0x02, // payload: feed_um_rev[23:8] | FEED_POSITIVE | axes[1:0]
    CMD_START_TAPER   = 0x03, // payload: (ratios pre-set via CMD_SET_RATIO)
    CMD_JOG_START     = 0x04, // payload: duration_ms[23:8] | axis[7:4] | forward[0]
    CMD_JOG_STOP      = 0x05,
    CMD_INDEX_TO      = 0x06, // payload: angle_tenths (0–3599)
    CMD_DISARM        = 0x07,
    CMD_DISENGAGE     = 0x08,
    CMD_FEED_HOLD     = 0x09, // payload: for a cycle, the reason (cycle_hold_t), 0 = operator
    CMD_RESUME        = 0x0A,
    CMD_RESET_FAULT   = 0x0B,
    CMD_SET_STARTS    = 0x0C, // payload: starts[15:8] | start_index[7:0]
    CMD_PARK          = 0x0D, // see els_fsm_park_core0()
    CMD_CYCLE_READY   = 0x0E,
    CMD_CYCLE_START   = 0x0F, // also continues and resumes
    CMD_CYCLE_REPEAT  = 0x10,
    CMD_CYCLE_STOP    = 0x11,
} els_cmd_opcode_t;

typedef struct {
    els_state_t      state;
    els_fault_code_t fault;
    int32_t          z_pos_steps;
    int32_t          x_pos_steps;
    int32_t          c_pos_steps;
    int32_t          spindle_count;
    float            spindle_rpm;
    int32_t          z_backlog;
    int32_t          x_backlog;
    bool             index_latched;
    bool             estop;
} els_status_t;

// Init FSM and all sub-modules. Call after spindle_init and stepper_init.
void els_fsm_init(void);

// Advance FSM by one tick. Core 0 hot loop. __not_in_flash_func.
void els_fsm_step(void);

// Run a command and return once it has taken effect. Commands always execute on
// Core 0: called there (buttons) they run at once; called from Core 1 (protocol)
// they are queued for the next els_fsm_step(). __not_in_flash_func.
void els_fsm_event(els_cmd_opcode_t cmd, uint32_t payload);

els_state_t      els_fsm_get_state(void);
els_fault_code_t els_fsm_get_fault(void);

// True while the axis is jogging in this direction and has not begun to stop.
bool             els_fsm_jogging(stepper_axis_t axis, bool forward);

// True when held and asked to resume: a feed goes on once it has stopped, a thread also
// waits for the spindle angle.
bool             els_fsm_resume_pending(void);

// Core 1: hold Core 0 in RAM, with interrupts off, so that flash can be written.
// Only while nothing moves; returns false otherwise. Always pair with release.
bool els_fsm_park_core0(void);
void els_fsm_release_core0(void);

// Publish status snapshot (double-buffer swap). Core 0. __not_in_flash_func.
void els_fsm_publish_status(float spindle_rpm);

// Read latest published status. Safe to call from Core 1.
const els_status_t *els_fsm_status_read(void);

#endif // ELS_FSM_H
