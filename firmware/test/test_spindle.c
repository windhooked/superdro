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
    printf("All spindle tests passed!\n\n");
    return 0;
}
