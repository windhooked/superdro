// Cycle-by-cycle model of the PIO state machines, for test_pulses.c. It covers what
// stepper.pio uses: pull, mov, jmp, jmp x-- and one side-set pin. Every SDK call lets the
// state machines run on for a while, as they do next to the CPU.
#ifndef SIM_HARDWARE_PIO_H
#define SIM_HARDWARE_PIO_H

#include <stdbool.h>
#include <stdint.h>
#include "pico/stdlib.h"

typedef struct sim_sm {
    bool     enabled, latched, pin;
    uint16_t instr;              // latched by exec and stalled
    uint32_t pc, x, y, osr;
    uint32_t fifo[4];
    int      level;
    // Results
    uint64_t rise, fall;         // time of the last rising and falling edge
    int      pulses;
    uint32_t shortest, longest;  // pulse widths, cycles
    uint32_t gap;                // shortest pause between two pulses, cycles
} sim_sm_t;

typedef struct pio_hw *PIO;
#define pio0 ((PIO)0)
#define pio1 ((PIO)1)

extern sim_sm_t sim_sm[4];
extern uint64_t sim_now;
extern int      sim_cpu_cycles;      // duration of one SDK call

typedef struct { const uint16_t *instructions; uint8_t length; int8_t origin; } pio_program_t;
typedef struct { uint32_t unused; } pio_sm_config;

void sim_exec(uint sm, uint16_t instr);
void sim_run(uint32_t cycles);
static inline void sim_cpu(void) { sim_run((uint32_t)sim_cpu_cycles); }

extern const uint16_t *sim_program;
static inline uint pio_add_program(PIO p, const pio_program_t *prog) { (void)p; sim_program = prog->instructions; return 0; }

enum pio_src_dest { pio_x = 1, pio_y = 2, pio_osr = 7 };
static inline uint pio_encode_pull(bool if_empty, bool block) { return 0x8080u | (if_empty ? 0x40u : 0u) | (block ? 0x20u : 0u); }
static inline uint pio_encode_mov(enum pio_src_dest d, enum pio_src_dest s) { return 0xa000u | ((uint)d << 5) | (uint)s; }
static inline uint pio_encode_jmp(uint addr) { return addr; }

static inline void pio_sm_exec(PIO p, uint sm, uint instr) { (void)p; sim_exec(sm, (uint16_t)instr); sim_cpu(); }
static inline void pio_sm_set_enabled(PIO p, uint sm, bool e) { (void)p; sim_sm[sm].enabled = e; sim_cpu(); }
static inline void pio_sm_clear_fifos(PIO p, uint sm) { (void)p; sim_sm[sm].level = 0; sim_cpu(); }
static inline void pio_sm_restart(PIO p, uint sm) { (void)p; sim_sm[sm].latched = false; sim_cpu(); }
static inline bool pio_sm_is_tx_fifo_full(PIO p, uint sm) { (void)p; return sim_sm[sm].level == 4; }
static inline uint pio_sm_get_tx_fifo_level(PIO p, uint sm) { (void)p; return (uint)sim_sm[sm].level; }
static inline void pio_sm_put(PIO p, uint sm, uint32_t v) {
    (void)p;
    if (sim_sm[sm].level < 4) sim_sm[sm].fifo[sim_sm[sm].level++] = v;
    sim_cpu();
}
static inline void pio_sm_put_blocking(PIO p, uint sm, uint32_t v) {
    while (pio_sm_is_tx_fifo_full(p, sm)) sim_run(1);
    pio_sm_put(p, sm, v);
}
static inline void pio_sm_init(PIO p, uint sm, uint pc, const pio_sm_config *c) {
    (void)c;
    pio_sm_set_enabled(p, sm, false);
    pio_sm_clear_fifos(p, sm);
    pio_sm_restart(p, sm);
    pio_sm_exec(p, sm, pio_encode_jmp(pc));
}

static inline void pio_gpio_init(PIO p, uint pin) { (void)p; (void)pin; }
static inline void pio_sm_set_consecutive_pindirs(PIO p, uint sm, uint pin, uint n, bool out) { (void)p; (void)sm; (void)pin; (void)n; (void)out; }
static inline void sm_config_set_sideset_pins(pio_sm_config *c, uint pin) { (void)c; (void)pin; }
static inline void sm_config_set_clkdiv(pio_sm_config *c, float d) { (void)c; (void)d; }
static inline void sm_config_set_out_shift(pio_sm_config *c, bool r, bool a, uint b) { (void)c; (void)r; (void)a; (void)b; }

#endif
