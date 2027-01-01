// Step pulses at the output pins: stepper.c runs against a model of the PIO state machines
// (pio_sim/), so pulses that nobody asked for, or cut short, can be seen.

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "stepper.h"
#include "config.h"
#include "hardware/clocks.h"
#include "hardware/pio.h"

#define TEST(name) static void name(void)
#define RUN(name) do { printf("  " #name "..."); name(); printf(" OK\n"); } while(0)

sim_sm_t sim_sm[4];
uint64_t sim_now;
int      sim_cpu_cycles;
const uint16_t *sim_program;

// ---- Model ----

static uint32_t *reg(sim_sm_t *s, uint n) {
    static uint32_t null;
    return n == pio_x ? &s->x : n == pio_y ? &s->y : n == pio_osr ? &s->osr : &null;
}

static void set_pin(sim_sm_t *s, bool level) {
    if (level && !s->pin) {
        if (s->pulses > 0 && sim_now - s->fall < s->gap) s->gap = (uint32_t)(sim_now - s->fall);
        s->rise = sim_now;
        s->pulses++;
    }
    if (!level && s->pin) {
        uint32_t w = (uint32_t)(sim_now - s->rise);
        if (w < s->shortest) s->shortest = w;
        if (w > s->longest)  s->longest  = w;
        s->fall = sim_now;
    }
    s->pin = level;
}

// Returns false if the instruction stalls. *pc is where the program goes on
static bool execute(sim_sm_t *s, uint16_t in, uint32_t *pc) {
    set_pin(s, in & 0x1000);                      // side-set, also while stalled
    switch (in >> 13) {
    case 0:                                       // jmp, jmp x--
        if (((in >> 5) & 7) == 2) { if (s->x-- != 0) *pc = in & 31; }
        else *pc = in & 31;
        return true;
    case 4:                                       // pull
        if (s->level == 0) {
            if (in & 0x20) return false;
            s->osr = s->x;
            return true;
        }
        s->osr = s->fifo[0];
        memmove(s->fifo, s->fifo + 1, 3 * sizeof(uint32_t));
        s->level--;
        return true;
    case 5:                                       // mov
        *reg(s, (in >> 5) & 7) = *reg(s, in & 7);
        return true;
    }
    assert(!"instruction not modelled");
    return true;
}

void sim_exec(uint sm, uint16_t instr) {
    sim_sm_t *s = &sim_sm[sm];
    s->latched = !execute(s, instr, &s->pc);      // replaces a stalled instruction
    s->instr   = instr;
}

void sim_run(uint32_t cycles) {
    while (cycles--) {
        sim_now++;
        for (int i = 0; i < 4; i++) {
            sim_sm_t *s = &sim_sm[i];
            if (s->latched) { s->latched = !execute(s, s->instr, &s->pc); continue; }
            if (!s->enabled) continue;
            uint32_t next = s->pc == 4 ? 0 : s->pc + 1;
            if (execute(s, sim_program[s->pc], &next)) s->pc = next;
        }
    }
}

// ---- Tests ----

#define CYCLES(us) ((uint32_t)((us) * (float)clock_get_hz(clk_sys) / 1e6f))
static struct { stepper_axis_t axis; uint32_t width; } k_axes[] = {
    {AXIS_Z, 0}, {AXIS_X, 0}, {AXIS_C, 0},       // widths set in main()
};

static void clear_results(void) {
    for (int i = 0; i < 4; i++) { sim_sm[i].pulses = 0; sim_sm[i].shortest = UINT32_MAX; sim_sm[i].longest = 0; sim_sm[i].gap = UINT32_MAX; }
}
static void setup(int cpu_cycles) {
    memset(sim_sm, 0, sizeof(sim_sm));
    sim_now = 0;
    sim_cpu_cycles = cpu_cycles;
    clear_results();
    stepper_init();
    sim_run(2000);
}

TEST(test_no_pulse_at_power_up) {
    for (int cpu = 1; cpu < 40; cpu += 3) {
        setup(cpu);
        for (int i = 0; i < 3; i++) assert(sim_sm[i].pulses == 0);
    }
}

TEST(test_one_pulse_per_step) {
    for (int a = 0; a < 3; a++) {
        setup(8);
        for (int i = 0; i < 4; i++) assert(stepper_push_period(k_axes[a].axis, 5000));
        sim_run(4 * 5000 + 100);
        const sim_sm_t *s = &sim_sm[a];
        assert(s->pulses == 4 && stepper_queue_empty(k_axes[a].axis));
        assert(s->shortest == k_axes[a].width && s->longest == k_axes[a].width);
    }
}

// However short the period, the drive sees a whole pulse and a whole pause
TEST(test_pause_between_pulses) {
    const uint32_t periods[] = {0, 100, 503, 504, 625, 812, 813, 814, 125000000u / STEPPER_MAX_RATE};
    for (int a = 0; a < 3; a++) for (unsigned p = 0; p < sizeof(periods) / sizeof(periods[0]); p++) {
        setup(8);
        for (int i = 0; i < 4; i++) assert(stepper_push_period(k_axes[a].axis, periods[p]));
        sim_run(5000);
        const sim_sm_t *s = &sim_sm[a];
        assert(s->pulses == 4);
        assert(s->shortest == k_axes[a].width && s->longest == k_axes[a].width);
        assert((float)s->gap >= 2.5f * (float)clock_get_hz(clk_sys) / 1e6f);
    }
}

// Whenever the stop comes, no pulse follows it and none is cut short
TEST(test_stop_makes_no_stray_pulse) {
    for (int a = 0; a < 3; a++) for (int cpu = 1; cpu <= 25; cpu += 12) for (int at = 0; at < 2200; at += at < 40 ? 1 : 13) {
        setup(cpu);
        sim_sm_t *s = &sim_sm[a];
        for (int i = 0; i < 4; i++) stepper_push_period(k_axes[a].axis, 2000);
        sim_run((uint32_t)at);
        stepper_stop(k_axes[a].axis);
        int made = s->pulses + (s->pc == 1);      // a step that has just been taken
        sim_run(7000);
        assert(s->pulses == made);
        assert(s->shortest == k_axes[a].width && s->longest == k_axes[a].width);

        // And it still works: steps as asked, no more
        clear_results();
        for (int i = 0; i < 3; i++) stepper_push_period(k_axes[a].axis, 2000);
        sim_run(7000);
        assert(s->pulses == 3 && s->shortest == k_axes[a].width && s->longest == k_axes[a].width);
    }
}

TEST(test_stop_at_rest_makes_no_pulse) {
    for (int a = 0; a < 3; a++) for (int cpu = 1; cpu < 40; cpu += 3) {
        setup(cpu);
        stepper_stop(k_axes[a].axis);
        sim_run(7000);
        assert(sim_sm[a].pulses == 0);
    }
}

int main(void) {
    config_load();
    k_axes[0].width = k_axes[1].width = CYCLES(4.0f);
    k_axes[2].width = CYCLES(5.0f);
    printf("Step pulse tests:\n");
    RUN(test_no_pulse_at_power_up);
    RUN(test_one_pulse_per_step);
    RUN(test_pause_between_pulses);
    RUN(test_stop_at_rest_makes_no_pulse);
    RUN(test_stop_makes_no_stray_pulse);
    printf("All step pulse tests passed!\n\n");
    return 0;
}
