// Unit tests for status.c — what the UI is told about the machine.
// Uses the real encoder, protocol and ELS modules.

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "status.h"
#include "config.h"
#include "encoder.h"
#include "els.h"
#include "stepper.h"
#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "hardware/flash.h"
#include "quadrature.pio.h"

#define TEST(name) static void name(void)
#define RUN(name) do { printf("  " #name "..."); name(); printf(" OK\n"); } while(0)
#define ASSERT_MM(a, b) assert(fabsf((a) - (b)) < 0.001f)

#define SM_X 1
#define SM_Z 2

static void setup(void) {
    memset(_mock_flash, 0xFF, sizeof(_mock_flash));
    memset(s_counts, 0, sizeof(int32_t) * 4);
    config_load();
    config_recalculate();
    encoder_init();
    encoder_update();
    stepper_init();
    els_init();
    protocol_init();
}

static void move_scale(int sm, int32_t counts) {
    s_counts[sm] += counts;
    encoder_update();
}

static status_snapshot_t build(els_status_t els) {
    status_snapshot_t s;
    status_build(&s, &els);
    return s;
}

static void send(const char *line) {
    _mock_rx_input = line;
    protocol_process_rx();
}

TEST(test_position_follows_scales) {
    setup();
    move_scale(SM_X, 1000);    // 5 um per count
    move_scale(SM_Z, -2000);
    status_snapshot_t s = build((els_status_t){0});
    ASSERT_MM(s.x_pos_mm, 5.0f);
    ASSERT_MM(s.z_pos_mm, -10.0f);
}

TEST(test_steps_do_not_move_position) {
    setup();
    status_snapshot_t s = build((els_status_t){ .z_pos_steps = 5000, .x_pos_steps = -700 });
    ASSERT_MM(s.x_pos_mm, 0.0f);
    ASSERT_MM(s.z_pos_mm, 0.0f);
    assert(s.z_pos_steps == 5000);
    assert(s.x_pos_steps == -700);
}

TEST(test_zero_command) {
    setup();
    move_scale(SM_X, 1234);
    move_scale(SM_Z, 4321);
    send("{\"cmd\":\"zero\",\"axis\":\"x\"}\n");

    status_snapshot_t s = build((els_status_t){0});
    ASSERT_MM(s.x_pos_mm, 0.0f);
    ASSERT_MM(s.z_pos_mm, 21.605f);

    send("{\"cmd\":\"zero\",\"axis\":\"z\"}\n");
    move_scale(SM_Z, 200);
    ASSERT_MM(build((els_status_t){0}).z_pos_mm, 1.0f);
}

TEST(test_preset_command) {
    setup();
    move_scale(SM_X, 777);
    send("{\"cmd\":\"preset\",\"axis\":\"x\",\"value\":12.5}\n");
    ASSERT_MM(build((els_status_t){0}).x_pos_mm, 12.5f);
    move_scale(SM_X, -100);
    ASSERT_MM(build((els_status_t){0}).x_pos_mm, 12.0f);
}

TEST(test_state_mapping) {
    setup();
    assert(build((els_status_t){ .state = ELS_STATE_IDLE }).state == STATE_IDLE);
    assert(build((els_status_t){ .state = ELS_STATE_THREADING_ENGAGED }).state == STATE_THREADING);
    assert(build((els_status_t){ .state = ELS_STATE_JOG }).state == STATE_JOGGING);

    status_snapshot_t hold = build((els_status_t){ .state = ELS_STATE_THREADING_HOLD });
    assert(hold.state == STATE_FEED_HOLD && hold.feed_hold);

    status_snapshot_t fault = build((els_status_t){
        .state = ELS_STATE_FAULT, .fault = ELS_FAULT_ESTOP, .estop = true });
    assert(fault.state == STATE_ALARM && fault.els_fault == ELS_FAULT_ESTOP && fault.estop);
}

int main(void) {
    printf("Status tests:\n");
    RUN(test_position_follows_scales);
    RUN(test_steps_do_not_move_position);
    RUN(test_zero_command);
    RUN(test_preset_command);
    RUN(test_state_mapping);
    printf("All status tests passed!\n\n");
    return 0;
}
