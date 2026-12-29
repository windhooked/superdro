// Unit tests for encoder.c — X/Z scale position, zero and preset
// Compile with: gcc -I mocks -I ../src -o test_encoder test_encoder.c ../src/encoder.c ../src/config.c

#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "encoder.h"
#include "config.h"
#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "quadrature.pio.h"
#include "hardware/flash.h"

#define ASSERT_FLOAT_EQ(a, b, eps) assert(fabs((a) - (b)) < (eps))

#define TEST(name) static void name(void)
#define RUN(name) do { printf("  " #name "..."); name(); printf(" OK\n"); } while(0)

// Reset all mock state
static void reset_mocks(void) {
    _mock_time_us = 0;
    memset(_mock_flash, 0xFF, sizeof(_mock_flash));
    for (int i = 0; i < 4; i++) {
        mock_fifo_clear(i);
        s_counts[i] = 0;
        s_prev_state[i] = 0;
    }
}

TEST(test_init_no_crash) {
    reset_mocks();
    config_load();
    encoder_init();
}

TEST(test_x_axis_position) {
    reset_mocks();
    config_load();
    encoder_init();

    // X scale resolution = 0.005mm per count
    // 1000 counts = 5.0mm
    s_counts[1] = 1000;
    encoder_update();

    axis_position_t pos = x_axis_read();
    assert(pos.raw_count == 1000);
    ASSERT_FLOAT_EQ(pos.position_mm, 5.0f, 0.001f);
}

TEST(test_x_axis_zero) {
    reset_mocks();
    config_load();
    encoder_init();

    s_counts[1] = 2000;
    encoder_update();

    x_axis_zero();

    axis_position_t pos = x_axis_read();
    ASSERT_FLOAT_EQ(pos.position_mm, 0.0f, 0.001f);

    // Move further — should be relative to zero point
    s_counts[1] = 2500;
    encoder_update();
    pos = x_axis_read();
    ASSERT_FLOAT_EQ(pos.position_mm, 2.5f, 0.001f); // 500 * 0.005
}

TEST(test_x_axis_preset) {
    reset_mocks();
    config_load();
    encoder_init();

    s_counts[1] = 1000;
    encoder_update();

    x_axis_preset(10.0f); // Set current position to 10.0mm

    axis_position_t pos = x_axis_read();
    ASSERT_FLOAT_EQ(pos.position_mm, 10.0f, 0.001f);
}

TEST(test_preset_rounds_to_nearest_count) {
    reset_mocks();
    config_load();
    encoder_init();
    encoder_update();

    // Every 5 um step from -20 mm to +20 mm must land on its own count
    for (int32_t n = -4000; n <= 4000; n++) {
        x_axis_preset((float)n * 0.005f);
        z_axis_preset((float)n * 0.005f);
        assert(x_axis_read().raw_count == n);
        assert(z_axis_read().raw_count == n);
    }
}

TEST(test_x_axis_negative) {
    reset_mocks();
    config_load();
    encoder_init();

    s_counts[1] = -500;
    encoder_update();

    axis_position_t pos = x_axis_read();
    ASSERT_FLOAT_EQ(pos.position_mm, -2.5f, 0.001f);
}

TEST(test_z_axis_position) {
    reset_mocks();
    config_load();
    encoder_init();

    // Z scale resolution = 0.005mm per count (same default as X)
    // 2000 counts = 10.0mm
    s_counts[2] = 2000;
    encoder_update();

    axis_position_t pos = z_axis_read();
    assert(pos.raw_count == 2000);
    ASSERT_FLOAT_EQ(pos.position_mm, 10.0f, 0.001f);
}

TEST(test_z_axis_zero) {
    reset_mocks();
    config_load();
    encoder_init();

    s_counts[2] = 3000;
    encoder_update();

    z_axis_zero();

    axis_position_t pos = z_axis_read();
    ASSERT_FLOAT_EQ(pos.position_mm, 0.0f, 0.001f);

    // Move further — should be relative to zero point
    s_counts[2] = 3200;
    encoder_update();
    pos = z_axis_read();
    ASSERT_FLOAT_EQ(pos.position_mm, 1.0f, 0.001f); // 200 * 0.005
}

TEST(test_z_axis_preset) {
    reset_mocks();
    config_load();
    encoder_init();

    s_counts[2] = 1000;
    encoder_update();

    z_axis_preset(-50.0f); // Set current position to -50.0mm

    axis_position_t pos = z_axis_read();
    ASSERT_FLOAT_EQ(pos.position_mm, -50.0f, 0.001f);
}

TEST(test_z_axis_negative) {
    reset_mocks();
    config_load();
    encoder_init();

    s_counts[2] = -1000;
    encoder_update();

    axis_position_t pos = z_axis_read();
    ASSERT_FLOAT_EQ(pos.position_mm, -5.0f, 0.001f);
}

int main(void) {
    printf("Encoder tests:\n");
    RUN(test_init_no_crash);
    RUN(test_x_axis_position);
    RUN(test_x_axis_zero);
    RUN(test_x_axis_preset);
    RUN(test_preset_rounds_to_nearest_count);
    RUN(test_x_axis_negative);
    RUN(test_z_axis_position);
    RUN(test_z_axis_zero);
    RUN(test_z_axis_preset);
    RUN(test_z_axis_negative);
    printf("All encoder tests passed!\n\n");
    return 0;
}
