// stepper.pio as pioasm assembles it, for the model in hardware/pio.h
#ifndef SIM_STEPPER_PIO_H
#define SIM_STEPPER_PIO_H

#include "hardware/pio.h"

#define STEPPER_PULSE_WIDTH_US  2.5f

static const uint16_t stepper_program_instructions[] = {
    0x80a0,  // 0: pull block      side 0
    0xb022,  // 1: mov  x, y       side 1
    0x1042,  // 2: jmp  x--, 2     side 1
    0xa027,  // 3: mov  x, osr     side 0
    0x0044,  // 4: jmp  x--, 4     side 0
};
static const pio_program_t stepper_program = {stepper_program_instructions, 5, -1};

static inline pio_sm_config stepper_program_get_default_config(uint offset) {
    (void)offset;
    return (pio_sm_config){0};
}

#endif
