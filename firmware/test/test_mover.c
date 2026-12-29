// Moves to an exact position, on one axis or along a slanted line.

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "els.h"
#include "els_fsm.h"
#include "els_slave.h"
#include "mover.h"
#include "protocol.h"
#include "stepper.h"
#include "travel.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/flash.h"

#define TEST(name) static void name(void)
#define RUN(name) do { printf("  " #name "..."); name(); printf(" OK\n"); } while(0)

#include "motion_sim.h"

static mover_t        m;
static mover_limits_t lim;
static int32_t        pos[2];
static double         worst;        // greatest distance from the line, steps

static void begin(int32_t dz, int32_t dx) {
    setup();
    lim = (mover_limits_t){ .rate = {20000, 10000}, .accel = {40000, 40000} };
    pos[0] = pos[1] = 0;
    worst = 0;
    stepper_enable(AXIS_Z, true);
    stepper_enable(AXIS_X, true);
    mover_start(&m, dz, dx, &lim);
}

static mover_result_t pass(int32_t dz, int32_t dx, float want, bool stop) {
    _mock_time_us += LOOP_US;
    sim_run();
    double len = sqrt((double)dz * dz + (double)dx * dx);
    double off = fabs((double)sim[AXIS_Z].pos * dx - (double)sim[AXIS_X].pos * dz) / (len > 0 ? len : 1);
    if (off > worst) worst = off;
    return mover_step(&m, pos, want, stop);
}

static double finish(int32_t dz, int32_t dx, float want) {
    double t0 = (double)_mock_time_us;
    for (int i = 0; i < 100000000; i++) {
        if (pass(dz, dx, want, false) == MOVER_DONE) {
            assert(sim[AXIS_Z].pos == dz && sim[AXIS_X].pos == dx);
            assert(pos[AXIS_Z] == dz && pos[AXIS_X] == dx);
            assert(sim[AXIS_Z].count == 0 && sim[AXIS_X].count == 0);
            return ((double)_mock_time_us - t0) / 1e6;
        }
    }
    assert(!"never arrives");
    return 0;
}

TEST(test_ends_exactly) {
    const int32_t d[][2] = {{1, 0}, {-1, 0}, {0, 3}, {0, -500}, {20000, 0}, {-20000, 7},
                            {5000, 5000}, {-3001, 2999}, {17, -9000}, {0, 0}};
    for (size_t i = 0; i < sizeof(d) / sizeof(d[0]); i++) {
        begin(d[i][0], d[i][1]);
        finish(d[i][0], d[i][1], 1e9f);
    }
}

TEST(test_speed_and_acceleration) {
    begin(40000, 0);
    double t = finish(40000, 0, 1e9f);
    assert(sim[AXIS_Z].max_rate <= 20000 * 1.02);
    assert(fabs(t - (40000.0 / 20000 + 20000.0 / 40000)) < 0.06);     // trapezoid
    begin(2000, 0);                                                     // never reaches top speed
    assert(fabs(finish(2000, 0, 1e9f) - 2 * sqrt(2000.0 / 40000)) < 0.03);
}

TEST(test_slant_respects_both_axes) {
    begin(12000, 11000);
    finish(12000, 11000, 1e9f);
    assert(sim[AXIS_X].max_rate <= 10000 * 1.35);     // steps of the follower are not even
    assert(sim[AXIS_Z].max_rate <= 10000 * 12.0 / 11.0 * 1.02);
}

TEST(test_stays_on_the_line) {
    const int32_t d[][2] = {{8000, 1000}, {-8000, 3000}, {2500, -8000}, {6000, 6000}, {-7000, -6999}};
    const float want[] = {200, 3000, 1e9f};
    for (size_t i = 0; i < 5; i++) for (int w = 0; w < 3; w++) {
        begin(d[i][0], d[i][1]);
        finish(d[i][0], d[i][1], want[w]);
        assert(worst < 2.0);
    }
}

TEST(test_hold_and_carry_on) {
    begin(-9000, 4000);
    for (int i = 0; i < 40000; i++) pass(-9000, 4000, 8000, false);
    int32_t before = sim[AXIS_Z].pos;
    int n = 0;
    while (pass(-9000, 4000, 8000, true) != MOVER_STOPPED) n++;
    assert(n * LOOP_US < 350000);                                        // v/a = 0.2 s
    assert(abs(sim[AXIS_Z].pos - before) < 8000.0 * 8000 / 2 / 40000 * 1.6);
    before = sim[AXIS_Z].pos;
    for (int i = 0; i < 20000; i++) assert(pass(-9000, 4000, 8000, true) == MOVER_STOPPED);
    assert(sim[AXIS_Z].pos == before);
    finish(-9000, 4000, 8000);
    assert(worst < 2.0);
}

TEST(test_waits_for_the_spindle) {
    begin(6000, -2000);
    for (int i = 0; i < 40000; i++) pass(6000, -2000, 5000, false);
    for (int i = 0; i < 100000; i++) assert(pass(6000, -2000, 0, false) == MOVER_MOVING);
    int32_t before = sim[AXIS_Z].pos;
    for (int i = 0; i < 20000; i++) pass(6000, -2000, 0, false);
    assert(sim[AXIS_Z].pos == before);
    finish(6000, -2000, 5000);
    assert(worst < 2.0);
}

TEST(test_very_slow_feed) {
    begin(-50, 0);
    double t = finish(-50, 0, 5.0f);
    assert(t > 9.0 && t < 11.0);
}

int main(void) {
    printf("=== Mover Tests ===\n");
    RUN(test_ends_exactly);
    RUN(test_speed_and_acceleration);
    RUN(test_slant_respects_both_axes);
    RUN(test_stays_on_the_line);
    RUN(test_hold_and_carry_on);
    RUN(test_waits_for_the_spindle);
    RUN(test_very_slow_feed);
    printf("All mover tests passed!\n\n");
    return 0;
}
