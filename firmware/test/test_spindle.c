// Unit tests for spindle.c — DMA ring decode, rate/RPM estimate, index latch

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "spindle.h"
#include "config.h"
#include "pico/stdlib.h"
#include "hardware/flash.h"

#define TEST(name) static void name(void)
#define RUN(name) do { printf("  " #name "..."); name(); printf(" OK\n"); } while(0)

// Set by the DMA mock when spindle_init() configures its channel
void (*_mock_dma_push)(uint32_t word);

#define INDEX_BIT 0x04u

// Forward order of the {B,A} states
static const uint8_t k_ab[4] = {0, 1, 3, 2};
static int s_phase;

// spindle.c keeps its state in file statics, so every test measures relative
// to where the previous one left off.
static void step(int dir, bool index) {
    s_phase = (s_phase + dir) & 3;
    _mock_dma_push(k_ab[s_phase] | (index ? INDEX_BIT : 0u));
}

// Turn at a constant rate, calling spindle_update() every `chunk` edges
static void turn(int dir, int edges, int chunk, uint32_t us_per_chunk) {
    for (int i = 0; i < edges; i += chunk) {
        for (int j = 0; j < chunk; j++) step(dir, false);
        _mock_time_us += us_per_chunk;
        spindle_update();
    }
}

TEST(test_idle_after_init) {
    assert(spindle_update() == 0);
    assert(spindle_read_count() == 0);
    assert(spindle_direction() == 0);
    assert(spindle_read_rpm() == 0.0f);
    assert(!spindle_index_latched());
}

TEST(test_count_forward) {
    int32_t start = spindle_read_count();
    for (int i = 0; i < 4; i++) step(+1, false);
    _mock_time_us += 100;
    assert(spindle_update() == 4);
    assert(spindle_read_count() - start == 4);
    assert(spindle_direction() == 1);
}

TEST(test_count_reverse) {
    int32_t start = spindle_read_count();
    for (int i = 0; i < 4; i++) step(-1, false);
    _mock_time_us += 100;
    assert(spindle_update() == -4);
    assert(spindle_read_count() - start == -4);
    assert(spindle_direction() == -1);
}

TEST(test_count_across_ring_wrap) {
    // Far more edges than the 256-word ring holds
    int32_t start = spindle_read_count();
    turn(+1, 1000, 10, 100);
    assert(spindle_read_count() - start == 1000);
}

TEST(test_rpm) {
    // 4000 counts/rev. 40 edges per 500 us = 80,000 edges/s = 1200 RPM
    turn(+1, 4000, 40, 500);
    assert(spindle_read_rate_eps() > 79000 && spindle_read_rate_eps() < 81000);
    assert(fabsf(spindle_read_rpm() - 1200.0f) < 15.0f);

    // 7 edges per 30 us = 233,333 edges/s = 3500 RPM
    turn(+1, 4200, 7, 30);
    assert(fabsf(spindle_read_rpm() - 3500.0f) < 50.0f);
}

TEST(test_stop_decays_to_zero) {
    for (int i = 0; i < 40; i++) {
        _mock_time_us += 500001;
        spindle_update();
    }
    assert(spindle_direction() == 0);
    assert(spindle_read_rpm() == 0.0f);
}

TEST(test_index_ignored_until_armed) {
    step(+1, true);
    step(+1, false);
    _mock_time_us += 100;
    spindle_update();
    assert(!spindle_index_latched());
}

TEST(test_index_latch) {
    spindle_arm_start_offset(0);
    step(+1, false);
    spindle_update();
    assert(!spindle_index_latched());

    step(+1, true);
    step(+1, false);
    _mock_time_us += 100;
    spindle_update();
    assert(spindle_index_latched());

    spindle_index_latch_clear();
    assert(!spindle_index_latched());
}

TEST(test_index_latch_with_offset) {
    spindle_arm_start_offset(10);
    step(+1, true);
    spindle_update();
    assert(!spindle_index_latched());

    for (int i = 0; i < 9; i++) step(+1, false);
    spindle_update();
    assert(!spindle_index_latched());

    step(+1, false);
    _mock_time_us += 100;
    spindle_update();
    assert(spindle_index_latched());
}

TEST(test_offset_is_not_miscounted_by_vibration) {
    spindle_arm_start_offset(10);
    step(+1, true);
    for (int i = 0; i < 6; i++) step(+1, false);
    for (int i = 0; i < 5; i++) step(-1, false);
    for (int i = 0; i < 8; i++) step(+1, false);       // 9 past the index
    spindle_update();
    assert(!spindle_index_latched());
    step(+1, false);
    spindle_update();
    assert(spindle_index_latched());
}

TEST(test_start_needs_a_forward_index) {
    spindle_arm_start_offset(0);
    step(+1, false);
    step(-1, true);
    step(-1, false);
    spindle_update();
    assert(!spindle_index_latched());
    step(+1, true);
    spindle_update();
    assert(spindle_index_latched());
    step(+1, false);
    _mock_time_us += 100;
    spindle_update();
}

// ---- Index check ----

// Turn n counts forward or back, with an index pulse one edge wide every `cpr` counts,
// at `us` per 10 counts. Skips the index of turn number `missing`.
static int32_t s_at;
static void spin(int32_t n, int32_t cpr, uint32_t us, int32_t missing) {
    int dir = n < 0 ? -1 : 1;
    for (int32_t i = 0; i != n; i += dir) {
        s_at += dir;
        step(dir, s_at % cpr == 0 && s_at / cpr != missing);
        if (i % 10 == 0) { _mock_time_us += us; spindle_update(); }
    }
    spindle_update();
}
static void check_start(void) {
    s_at = 100;
    spindle_arm_start_offset(0);
}

TEST(test_index_ok_at_changing_speed) {
    check_start();
    // Speeds jump by up to 30 times between turns, first turn included
    static const uint32_t us[] = {600, 20, 300, 30, 25, 600, 20};
    for (int i = 0; i < 7; i++) {
        spin(4000, 4000, us[i], 0);
        assert(!spindle_index_fault());
    }
    _mock_time_us += 60000000;             // stopped for a minute
    spindle_update();
    spin(8000, 4000, 100, 0);
    assert(!spindle_index_fault());
}

TEST(test_index_ok_after_turning_back) {
    check_start();
    spin(9000, 4000, 50, 0);
    spin(-6500, 4000, 50, 0);
    spin(20, 4000, 50, 0);
    spin(-20, 4000, 50, 0);
    spin(17000, 4000, 50, 0);
    assert(!spindle_index_fault());
}

TEST(test_index_missing) {
    check_start();
    spin(10000, 4000, 50, 3);              // index of turn 3 is due at 12000
    assert(!spindle_index_fault());
    spin(4500, 4000, 50, 3);
    assert(spindle_index_fault());         // before the next one at 16000

    check_start();                         // no index at all
    spin(5900, 1 << 30, 50, 0);
    assert(!spindle_index_fault());
    spin(200, 1 << 30, 50, 0);
    assert(spindle_index_fault());
}

TEST(test_index_glitch) {
    check_start();
    spin(9000, 4000, 50, 0);
    step(+1, true);                        // a pulse where there should be none
    step(+1, false);
    spindle_update();
    assert(spindle_index_fault());
    spindle_index_latch_clear();
    assert(spindle_index_fault());         // stays until the check is started again
    spindle_index_check_start();
    assert(!spindle_index_fault());
}

TEST(test_index_catches_wrong_ppr) {
    check_start();
    spin(4096 * 2 + 200, 4096, 50, 0);     // 1024-line encoder, configured as 1000
    assert(spindle_index_fault());
}

TEST(test_index_catches_slow_count_loss) {
    check_start();
    int turns = 0;
    while (!spindle_index_fault() && turns < 20) { spin(3990, 3990, 50, 0); turns++; }
    assert(turns >= 4 && turns <= 6);      // 10 counts a turn, 40 allowed
}

int main(void) {
    memset(_mock_flash, 0xFF, sizeof(_mock_flash));
    config_load();
    spindle_init();

    printf("Spindle tests:\n");
    RUN(test_idle_after_init);
    RUN(test_count_forward);
    RUN(test_count_reverse);
    RUN(test_count_across_ring_wrap);
    RUN(test_rpm);
    RUN(test_stop_decays_to_zero);
    RUN(test_index_ignored_until_armed);
    RUN(test_index_latch);
    RUN(test_index_latch_with_offset);
    RUN(test_offset_is_not_miscounted_by_vibration);
    RUN(test_start_needs_a_forward_index);
    RUN(test_index_ok_at_changing_speed);
    RUN(test_index_ok_after_turning_back);
    RUN(test_index_missing);
    RUN(test_index_glitch);
    RUN(test_index_catches_wrong_ppr);
    RUN(test_index_catches_slow_count_loss);
    printf("All spindle tests passed!\n\n");
    return 0;
}
