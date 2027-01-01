#ifndef MOCK_STEPPER_PIO_H
#define MOCK_STEPPER_PIO_H

#include "hardware/pio.h"

// Stub PIO program (replaces auto-generated stepper.pio.h)
static const uint16_t stepper_program_instructions[] = { 0 };

static const pio_program_t stepper_program = {
    .instructions = stepper_program_instructions,
    .length = 1,
    .origin = -1,
};

static inline pio_sm_config stepper_program_get_default_config(uint offset) {
    (void)offset;
    return (pio_sm_config){0};
}

#endif // MOCK_STEPPER_PIO_H
