#ifndef STEPPER_H
#define STEPPER_H

#include <stdint.h>
#include <stdbool.h>
#include "els_engine.h"  // for stepper_axis_t

#define STEPPER_FIFO_DEPTH  4

// Step timing of the Z and X drives. The CL57T needs at least 2.5 us high and 2.5 us low.
#define STEPPER_PULSE_US    4.0f
#define STEPPER_MIN_LOW_US  2.5f      // all axes
#define STEPPER_MAX_RATE    150000u   // steps/s: pulse and pause fit, with a little to spare

// Initialize all three stepper axes (PIO1 SM0=Z, SM1=X, SM2=C).
// Loads the stepper PIO program once; configures per-axis pulse widths.
// Call before els_fsm_init. Not ISR-safe.
void stepper_init(void);

// Enable or disable an axis driver. Z/X: active-low enable pin. C: no enable pin.
// Core 0. __not_in_flash_func.
void stepper_enable(stepper_axis_t axis, bool en);

// Set step direction for an axis. true = forward.
// Core 0. __not_in_flash_func.
void stepper_set_dir(stepper_axis_t axis, bool forward);

// Push one step-delay word to the axis TX FIFO (non-blocking).
// Returns false if FIFO is full.
// Core 0. __not_in_flash_func.
bool stepper_push(stepper_axis_t axis, uint32_t delay_cycles);

// Queue one step lasting `period_cycles` in total, i.e. including the step pulse
// and the PIO overhead that stepper_push() adds on top of its delay. A period too short
// for the pulse and STEPPER_MIN_LOW_US is lengthened.
// Returns false if the FIFO is full.
// Core 0. __not_in_flash_func.
bool stepper_push_period(stepper_axis_t axis, uint32_t period_cycles);

// True when no steps are waiting. The last one may still be in progress.
// Core 0. __not_in_flash_func.
bool stepper_queue_empty(stepper_axis_t axis);

// Free TX FIFO slots for the given axis (0–4).
// Core 0. __not_in_flash_func.
unsigned int stepper_fifo_free(stepper_axis_t axis);

// Drop all waiting steps. A step pulse in progress is completed. Motor holds torque.
// Core 0. __not_in_flash_func.
void stepper_stop(stepper_axis_t axis);

// Compute delay_cycles for a target step rate (steps/sec).
// Returns UINT32_MAX if rate is 0 or exceeds hardware maximum.
// Pure math; callable from any context.
uint32_t stepper_delay_for_rate(stepper_axis_t axis, uint32_t steps_per_sec);

// -- Legacy single-axis API (Z only) for backward compat with main.c --
void     stepper_enable_z(bool en);
void     stepper_set_dir_z(bool forward);
bool     stepper_get_dir_z(void);
bool     stepper_push_step(uint32_t delay_cycles);   // Z only
uint32_t stepper_delay_from_rate(float steps_per_sec);
void     stepper_stop_z(void);
int32_t  stepper_get_position(void);                 // Z position
void     stepper_zero_position(void);
void     stepper_set_position(int32_t pos);
unsigned int stepper_fifo_free_z(void);
void     stepper_update(void);

#endif // STEPPER_H
