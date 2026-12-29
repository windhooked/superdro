// Unit tests for status.c — what the UI is told about the machine.
// Uses the real encoder, protocol and ELS modules.

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "status.h"
#include "config.h"
#include "encoder.h"
#include "els.h"
#include "stepper.h"
#include "travel.h"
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

// Machine coordinates belong to the travel limits: zero and preset leave them alone
TEST(test_machine_position) {
    setup();
    move_scale(SM_Z, 700);
    status_snapshot_t s = build((els_status_t){0});
    assert(!s.x_homed && !s.z_homed);

    send("{\"cmd\":\"set_home\",\"axis\":\"z\"}\n");
    move_scale(SM_Z, -400);
    send("{\"cmd\":\"zero\",\"axis\":\"z\"}\n");
    s = build((els_status_t){0});
    assert(!s.x_homed && s.z_homed);
    ASSERT_MM(s.z_mach_mm, -2.0f);
    ASSERT_MM(s.z_pos_mm, 0.0f);
    send("{\"cmd\":\"preset\",\"axis\":\"z\",\"value\":50}\n");
    ASSERT_MM(build((els_status_t){0}).z_mach_mm, -2.0f);
}

// Run fn with stdout going to a file, and return what it printed
static const char *capture(void (*fn)(void)) {
    static char out[4096];
    fflush(stdout);
    int saved = dup(1);
    FILE *f = tmpfile();
    dup2(fileno(f), 1);
    fn();
    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    rewind(f);
    out[fread(out, 1, sizeof(out) - 1, f)] = 0;
    fclose(f);
    return out;
}

static void send_config_list(void) { send("{\"cmd\":\"config_list\"}\n"); }
static void send_status(void) {
    status_snapshot_t s = build((els_status_t){ .state = ELS_STATE_THREADING_ENGAGED,
        .fault = ELS_FAULT_SCALE_MISMATCH, .z_pos_steps = INT32_MIN, .x_pos_steps = INT32_MIN,
        .c_pos_steps = INT32_MIN, .spindle_count = INT32_MIN,
        .z_backlog = INT32_MIN, .x_backlog = INT32_MIN });
    protocol_send_status(&s);
}

// Messages must fit their buffer even with long values
TEST(test_messages_are_complete) {
    setup();
    config_set("z_travel_min_mm", "-12345.678");
    config_set("x_travel_min_mm", "-12345.678");
    const char *list = capture(send_config_list);
    assert(strstr(list, "\"z_travel_min_mm\":-12345"));
    assert(strstr(list, "\"x_travel_max_mm\":"));
    assert(strcmp(list + strlen(list) - 3, "}}\n") == 0);

    assert(strstr(capture(send_status), "\"x_mach\":null,\"z_mach\":null,"));
    travel_set_home(AXIS_X, -1234.5f);
    const char *status = capture(send_status);
    assert(strstr(status, "\"x_mach\":-1234.500,\"z_mach\":null,"));
    assert(status[strlen(status) - 2] == '}');
}

int main(void) {
    printf("Status tests:\n");
    RUN(test_position_follows_scales);
    RUN(test_steps_do_not_move_position);
    RUN(test_zero_command);
    RUN(test_preset_command);
    RUN(test_state_mapping);
    RUN(test_machine_position);
    RUN(test_messages_are_complete);
    printf("All status tests passed!\n\n");
    return 0;
}
