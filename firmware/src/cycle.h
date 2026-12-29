#ifndef CYCLE_H
#define CYCLE_H

#include <stdint.h>
#include <stdbool.h>
#include "els_fsm.h"

// Turning cycles: a list of simple moves ("blocks") that the UI has worked out. The list
// is loaded completely and checked against the machine's limits before it can start.
// See docs/conversational-turning.md.
//
// Positions are micrometres in the coordinates of the readout, X as a radius.

#define CYCLE_MAX_BLOCKS 256

typedef enum {
    BLOCK_RAPID_X,   // x
    BLOCK_RAPID_Z,   // z
    BLOCK_CUT,       // x, z, a = feed in um per turn
    BLOCK_THREAD,    // z, a = X pull-out in um at the end (0: none)
    BLOCK_DWELL,     // a = turns of the spindle
    BLOCK_WAIT,      // a = cycle_wait_t, optional: skipped when not pausing
    BLOCK_DIAL,      // x: wait until X has been set there by hand; a = tolerance in um
    BLOCK_CLEAR,     // x: wait until X has been moved out this far by hand
} cycle_block_type_t;

typedef struct {
    uint8_t type;
    uint8_t optional;        // BLOCK_WAIT
    uint8_t start;           // BLOCK_THREAD: which start of a multi-start thread
    int32_t x, z, a;
} cycle_block_t;

typedef struct {
    int32_t id, n;
    int32_t box[4];          // x min, x max, z min, z max: nothing may leave it
    int32_t stock[2];        // radius and end face of the workpiece: no rapid may enter it
    int32_t pitch;           // of the threads, in 0.1 um
    bool    left_hand;
    uint8_t starts;
} cycle_head_t;

typedef enum {
    CYCLE_WAIT_NONE, CYCLE_WAIT_PASS, CYCLE_WAIT_MEASURE, CYCLE_WAIT_PART,
    CYCLE_WAIT_DIAL, CYCLE_WAIT_CLEAR,
} cycle_wait_t;

typedef enum {                // why a cycle holds
    CYCLE_HOLD_NONE, CYCLE_HOLD_OPERATOR, CYCLE_HOLD_SCREEN, CYCLE_HOLD_SPINDLE,
    CYCLE_HOLD_POSITION, CYCLE_HOLD_X_MOVED,
} cycle_hold_t;

// ---- Loading, Core 1. All return NULL or the reason for refusing. ----

const char *cycle_begin(const cycle_head_t *head);
const char *cycle_add(int32_t index, const cycle_block_t *block);
// Checks everything for these spindle speeds and makes the cycle ready to start.
// *block is the one that is wrong, or -1.
const char *cycle_check(float rpm_min, float rpm_max, int32_t *block);

const char *cycle_start(void);     // start, continue after a wait, or resume
const char *cycle_repeat(void);    // the last pass once more, while waiting
void        cycle_stop(void);
void        cycle_set_pause(bool on);

void        cycle_alive(void);     // the screen is still there
void        cycle_watch(void);     // call regularly: holds when it is not

typedef struct {
    int32_t      id, block, n;
    cycle_wait_t wait;
    cycle_hold_t hold;
    bool         pause;
    int32_t      done_id;          // the last one that came to its end, 0 if none
    int32_t      off_z, off_x;     // CYCLE_HOLD_POSITION: scale minus motor, um
} cycle_status_t;
void cycle_status(cycle_status_t *out);

static inline bool cycle_state(els_state_t s) {
    return s >= ELS_STATE_CYCLE_READY && s <= ELS_STATE_CYCLE_STOP;
}

// ---- Running, Core 0, called by els_fsm.c ----

void        cycle_init(void);
void        cycle_abort(void);                          // alarm: nothing moves any more
els_state_t cycle_command(els_cmd_opcode_t op, uint32_t payload, els_state_t state);
els_state_t cycle_step(els_state_t state, els_fault_code_t *fault);

#endif // CYCLE_H
