// Unit tests for the E-stop: latch, reported state, and operator reset.
// Uses the real safety, FSM, protocol and status modules.

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "els.h"
#include "encoder.h"
#include "pins.h"
#include "protocol.h"
#include "safety.h"
#include "status.h"
#include "stepper.h"
#include "pico/stdlib.h"
#include "hardware/flash.h"
#include "hardware/pio.h"

#define TEST(name) static void name(void)
#define RUN(name) do { printf("  " #name "..."); name(); printf(" OK\n"); } while(0)

// The normally closed switch holds the pin low; pressed, the pull-up takes it high
static void edge(uint32_t event) {
    if (_mock_gpio_irq_cb && (_mock_gpio_irq_events[PIN_ESTOP] & event)) {
        _mock_gpio_irq_cb(PIN_ESTOP, event);
    }
}

static void press_estop(void) {
    _mock_gpio_low_mask &= ~(1u << PIN_ESTOP);
    edge(GPIO_IRQ_EDGE_RISE);
}

static void release_estop(void) {
    _mock_gpio_low_mask |= 1u << PIN_ESTOP;
    edge(GPIO_IRQ_EDGE_FALL);
}

static void send(const char *line) {
    _mock_rx_input = line;
    protocol_process_rx();
}

static status_snapshot_t tick(void) {
    els_update();
    status_snapshot_t s;
    status_build(&s, els_status_read());
    return s;
}

static void setup(void) {
    release_estop();
    memset(_mock_flash, 0xFF, sizeof(_mock_flash));
    config_load();
    config_recalculate();
    encoder_init();
    stepper_init();
    els_init();
    safety_init();
    protocol_init();
    assert(tick().state == STATE_IDLE);
}

TEST(test_press_while_idle_raises_alarm) {
    setup();
    press_estop();
    status_snapshot_t s = tick();
    assert(s.state == STATE_ALARM);
    assert(s.estop);
    assert(s.els_fault == ELS_FAULT_ESTOP);
}

TEST(test_press_while_idle_sends_no_steps) {
    setup();
    for (uint sm = 0; sm < 3; sm++) mock_tx_fifo_clear(sm);
    press_estop();
    tick();
    for (uint sm = 0; sm < 3; sm++) assert(_mock_tx_fifo_count[sm] == 0);
}

TEST(test_press_while_jogging_disables_drive) {
    setup();
    send("{\"cmd\":\"jog\",\"axis\":0,\"dir\":1}\n");
    assert(tick().state == STATE_JOGGING);
    assert(_mock_gpio_state[PIN_Z_ENABLE] == false);   // active low: enabled
    press_estop();
    assert(tick().state == STATE_ALARM);
    assert(_mock_gpio_state[PIN_Z_ENABLE] == true);
}

TEST(test_release_alone_stays_latched) {
    setup();
    press_estop();
    tick();
    release_estop();
    status_snapshot_t s = tick();
    assert(s.state == STATE_ALARM && s.estop);
}

TEST(test_short_press_is_latched) {
    // Pressed and released between two passes of the control loop
    setup();
    press_estop();
    release_estop();
    assert(tick().state == STATE_ALARM);
}

TEST(test_reset_refused_while_pressed) {
    setup();
    press_estop();
    tick();
    assert(!els_reset_fault());
    send("{\"cmd\":\"reset_fault\"}\n");
    status_snapshot_t s = tick();
    assert(s.state == STATE_ALARM && s.estop);
}

TEST(test_reset_after_release) {
    setup();
    press_estop();
    tick();
    release_estop();
    send("{\"cmd\":\"reset_fault\"}\n");
    status_snapshot_t s = tick();
    assert(s.state == STATE_IDLE && !s.estop);
    assert(s.els_fault == ELS_FAULT_NONE);
    assert(!safety_alarm_active());

    // and it works a second time
    press_estop();
    assert(tick().state == STATE_ALARM);
}

TEST(test_motion_refused_until_reset) {
    setup();
    press_estop();
    tick();
    release_estop();
    send("{\"cmd\":\"jog\",\"axis\":0,\"dir\":1}\n");
    assert(els_get_state() == ELS_STATE_FAULT);

    // Reset must not start the refused move
    send("{\"cmd\":\"reset_fault\"}\n");
    assert(tick().state == STATE_IDLE);
    assert(_mock_gpio_state[PIN_Z_ENABLE] == true);
}

TEST(test_pressed_at_boot) {
    setup();
    _mock_gpio_low_mask &= ~(1u << PIN_ESTOP);
    els_init();
    safety_init();
    assert(tick().state == STATE_ALARM);
}

TEST(test_nothing_connected_is_an_alarm) {
    // No switch, or its wire is off: only the pull-up is left on the pin
    setup();
    _mock_gpio_low_mask = 0;
    els_init();
    safety_init();
    assert(_mock_gpio_pull_ups & (1u << PIN_ESTOP));
    assert(tick().state == STATE_ALARM);
    send("{\"cmd\":\"reset_fault\"}\n");
    assert(tick().state == STATE_ALARM);
}

TEST(test_wire_that_comes_loose_is_noticed_without_an_edge) {
    setup();
    _mock_gpio_low_mask &= ~(1u << PIN_ESTOP);
    assert(tick().state == STATE_ALARM);
}

TEST(test_other_pins_do_not_trip_estop) {
    setup();
    _mock_gpio_irq_cb(PIN_SPINDLE_INDEX, GPIO_IRQ_EDGE_RISE);
    status_snapshot_t s = tick();
    assert(s.state == STATE_IDLE && !s.estop);
}

int main(void) {
    printf("E-stop tests:\n");
    RUN(test_press_while_idle_raises_alarm);
    RUN(test_press_while_idle_sends_no_steps);
    RUN(test_press_while_jogging_disables_drive);
    RUN(test_release_alone_stays_latched);
    RUN(test_short_press_is_latched);
    RUN(test_reset_refused_while_pressed);
    RUN(test_reset_after_release);
    RUN(test_motion_refused_until_reset);
    RUN(test_pressed_at_boot);
    RUN(test_nothing_connected_is_an_alarm);
    RUN(test_wire_that_comes_loose_is_noticed_without_an_edge);
    RUN(test_other_pins_do_not_trip_estop);
    printf("All E-stop tests passed!\n\n");
    return 0;
}
