// Turning cycles: the real protocol, checker, runner and motion code against a simulated
// spindle, step generators and glass scales.

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "cycle.h"
#include "els.h"
#include "els_fsm.h"
#include "encoder.h"
#include "protocol.h"
#include "stepper.h"
#include "travel.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/flash.h"

#define TEST(name) static void name(void)
#define RUN(name) do { printf("  " #name "..."); name(); printf(" OK\n"); } while(0)

#include "motion_sim.h"

static bool   screen;               // the UI sends its sign of life
static double min_x_inside;         // smallest radius with the tool beside the workpiece
static double max_z, min_z;

static double x_mm(void) { return x_axis_read().position_mm; }
static double z_mm(void) { return z_axis_read().position_mm; }
static els_state_t state(void) { return els_get_state(); }
static cycle_status_t cyc(void) { cycle_status_t s; cycle_status(&s); return s; }

static int ticks;
static void step1(void) {
    if (ticks > 20000000) {         // 200 s: stuck
        printf("stuck: state %d, hold %d, wait %d, block %d, x %.3f, z %.3f, off %d %d\n", state(), cyc().hold,
               cyc().wait, (int)cyc().block, x_mm(), z_mm(), (int)cyc().off_x, (int)cyc().off_z);
        assert(!"stuck");
    }
    tick();
    if (++ticks % 2000 == 0) {      // every 20 ms, as on Core 1
        if (screen) send("{\"cmd\":\"alive\"}\n");
        cycle_watch();
    }
    if (z_mm() < 0 && x_mm() < min_x_inside) min_x_inside = x_mm();
    if (z_mm() > max_z) max_z = z_mm();
    if (z_mm() < min_z) min_z = z_mm();
}
static void go(double ms) {
    for (int i = 0; i < (int)(ms * 1000 / LOOP_US); i++) step1();
}
// Until it is in this state, or fail after 100 s
static void until(els_state_t want) {
    for (int i = 0; i < 10000000 && state() != want; i++) {
        step1();
        if (state() == ELS_STATE_FAULT && want != ELS_STATE_FAULT) {
            printf("alarm %d in block %d\n", els_fsm_get_fault(), (int)cyc().block);
            assert(!"alarm");
        }
    }
    if (state() != want) printf("state %d, hold %d, block %d, off %d %d\n", state(), cyc().hold,
                                (int)cyc().block, (int)cyc().off_z, (int)cyc().off_x);
    assert(state() == want);
}

// A machine with the tool at radius 12, 2 mm in front of a bar of 20 mm diameter
static void machine(bool x_motor) {
    setup();
    config_set("x_motor", x_motor ? "true" : "false");
    x_axis_preset(12.0f);
    z_axis_preset(2.0f);
    rpm = 300;
    screen = true;
    ticks = 0;
    min_x_inside = 1000; max_z = -1000; min_z = 1000;
    cycle_alive();
    run_ms(5);
}

static const char *HEAD = "\"box\":[0,15000,-40000,12000],\"stock\":[10000,0]";

static void load(const char *extra, const char *const *blocks) {
    char line[256];
    int n = 0;
    while (blocks[n]) n++;
    snprintf(line, sizeof(line), "{\"cmd\":\"cycle_begin\",\"id\":7,\"n\":%d,%s%s}\n", n, HEAD, extra);
    send(line);
    for (int i = 0; i < n; i++) {
        snprintf(line, sizeof(line), "{\"cmd\":\"cycle_add\",\"i\":%d,\"b\":%s}\n", i, blocks[i]);
        send(line);
    }
}
static void ready(const char *extra, const char *const *blocks) {
    int32_t bad;
    load(extra, blocks);
    const char *why = cycle_check(280, 320, &bad);
    if (why) printf("block %d: %s\n", (int)bad, why);
    assert(why == NULL && state() == ELS_STATE_CYCLE_READY);
}
static void refused(const char *extra, const char *const *blocks, int32_t at, const char *reason) {
    int32_t bad;
    load(extra, blocks);
    const char *why = cycle_check(280, 320, &bad);
    if (!why || !strstr(why, reason) || bad != at) printf("got block %d: %s\n", (int)bad, why ? why : "accepted");
    assert(why && strstr(why, reason) && bad == at);
    assert(state() == ELS_STATE_IDLE);
}
#define L(...) (const char *const[]){ __VA_ARGS__, NULL }
#define NEAR(a, b, tol) do { double a_ = (a), b_ = (b); \
    if (fabs(a_ - b_) > (tol)) { printf("%.4f instead of %.4f\n", a_, b_); assert(!"position"); } } while (0)

#define TURNING L("[\"r\",\"x\",9000]", "[\"c\",9000,-20000,200]", "[\"r\",\"x\",11000]", \
                  "[\"r\",\"z\",2000]", "[\"w\",\"pass\",1]", \
                  "[\"r\",\"x\",8500]", "[\"c\",8500,-20000,200]", "[\"r\",\"x\",11000]", \
                  "[\"r\",\"z\",2000]")

TEST(test_turning_with_x_motor) {
    machine(true);
    ready("", TURNING);
    assert(cycle_start() == NULL);
    until(ELS_STATE_CYCLE_WAIT);
    assert(cyc().wait == CYCLE_WAIT_PASS && cyc().block == 4);
    NEAR(min_x_inside, 9.0, 0.011);
    NEAR(min_z, -20.0, 0.011);
    NEAR(x_mm(), 11.0, 0.011);
    NEAR(z_mm(), 2.0, 0.011);
    assert(sim[AXIS_Z].enabled && sim[AXIS_X].enabled);
    assert(cycle_start() == NULL);
    until(ELS_STATE_IDLE);
    NEAR(min_x_inside, 8.5, 0.011);
    NEAR(min_z, -20.0, 0.011);
    assert(cyc().done_id == 7);
    assert(!sim[AXIS_Z].enabled && !sim[AXIS_X].enabled);
    assert(!sim[AXIS_Z].steps_while_disabled && !sim[AXIS_X].steps_while_disabled);
}

TEST(test_feed_is_per_turn) {
    machine(true);
    ready("", TURNING);
    cycle_start();
    while (z_mm() > -5) step1();
    NEAR(speed_mm_s(AXIS_Z, 200), 1.0, 0.03);      // 300 rpm x 0.2 mm
    rpm = 315;                                       // follows the spindle
    go(100);
    NEAR(speed_mm_s(AXIS_Z, 200), 1.05, 0.03);
}

TEST(test_without_pauses) {
    machine(true);
    ready("", TURNING);
    send("{\"cmd\":\"cycle_pause\",\"on\":0}\n");
    cycle_start();
    while (state() != ELS_STATE_IDLE) { step1(); assert(state() != ELS_STATE_CYCLE_WAIT); }
    NEAR(min_x_inside, 8.5, 0.011);
    send("{\"cmd\":\"cycle_pause\",\"on\":1}\n");
}

TEST(test_repeat_pass) {
    machine(true);
    ready("", L("[\"r\",\"x\",9000]", "[\"c\",9000,-5000,200]", "[\"r\",\"x\",11000]", "[\"r\",\"z\",2000]",
                "[\"w\",\"measure\"]", "[\"r\",\"x\",8000]", "[\"c\",8000,-5000,200]", "[\"r\",\"x\",11000]"));
    assert(cycle_repeat() != NULL);
    cycle_start();
    until(ELS_STATE_CYCLE_WAIT);
    min_x_inside = 1000; min_z = 1000;
    assert(cycle_repeat() == NULL);
    until(ELS_STATE_CYCLE_WAIT);
    assert(cyc().block == 4);
    NEAR(min_x_inside, 9.0, 0.011);
    NEAR(min_z, -5.0, 0.011);
}

TEST(test_taper) {
    machine(true);
    ready("", L("[\"r\",\"x\",8000]", "[\"c\",8000,0,200]", "[\"c\",10000,-10000,100]", "[\"r\",\"x\",11000]"));
    cycle_start();
    while (cyc().block < 2) step1();
    double worst = 0;
    while (cyc().block == 2) {
        step1();
        double off = fabs((x_mm() - 8.0) - (-z_mm() * 0.2));
        if (off > worst) worst = off;
    }
    assert(worst < 0.02);
    until(ELS_STATE_IDLE);
    NEAR(min_z, -10.0, 0.011);
}

// Distance of the tool from the groove through z = 0 at spindle angle 0, in turns
static double groove(double pitch) {
    double turns = spindle_pos / CPR + (sim[AXIS_Z].pos / (double)config_get_all()->z_steps_per_mm + 2.0) / pitch;
    return turns - floor(turns);
}
static double apart(double a, double b) { double d = fabs(a - b); return d > 0.5 ? 1 - d : d; }

#define THREAD15 ",\"pitch\":15000,\"dir\":\"rh\",\"starts\":1"

TEST(test_thread_with_x_motor) {
    machine(true);
    ready(THREAD15, L("[\"r\",\"z\",6000]",
        "[\"r\",\"x\",9700]", "[\"t\",-15000,0,1300]", "[\"r\",\"z\",6000]",
        "[\"r\",\"x\",9400]", "[\"t\",-15000,0,1600]", "[\"r\",\"z\",6000]",
        "[\"r\",\"x\",9100]", "[\"t\",-15000,0,1900]", "[\"r\",\"z\",6000]"));
    cycle_start();
    double first = -1;
    for (int k = 0; k < 3; k++) {
        while (cyc().block != 2 + 3 * k || z_mm() > 0) step1();
        double g = groove(1.5);
        if (first < 0) first = g;
        double worst = 0;
        while (z_mm() > -15.0) { step1(); double d = apart(groove(1.5), first); if (d > worst) worst = d; }
        assert(worst * 1.5 < 0.02);
        // In step until X is out of the thread
        while (x_mm() < 10.0) { step1(); assert(apart(groove(1.5), first) * 1.5 < 0.02); }
        while (cyc().block == 2 + 3 * k) step1();
        NEAR(x_mm(), 11.0, 0.011);
        go(37);                                    // the next pass begins at another angle
    }
    until(ELS_STATE_IDLE);
    NEAR(min_x_inside, 9.1, 0.011);
    assert(min_z > -17.5);
}

TEST(test_multi_start_uses_the_offset) {
    machine(true);
    ready(",\"pitch\":30000,\"dir\":\"rh\",\"starts\":2", L("[\"r\",\"z\",10000]",
        "[\"r\",\"x\",9700]", "[\"t\",-15000,1,1300]"));
    cycle_start();
    while (cyc().block != 2) step1();
    go(5);
    assert(armed_offset == CPR / 2);
}

static void dial(double radius) { hand_mm[1] = radius - 12.0; go(5); }

#define HAND_THREAD L("[\"k\",11000]", "[\"r\",\"z\",6000]", "[\"x\",9700,20]", "[\"t\",-15000,0,0]", \
    "[\"k\",10500]", "[\"r\",\"z\",6000]", "[\"w\",\"pass\",1]", "[\"x\",9400,20]", "[\"t\",-15000,0,0]", \
    "[\"k\",10500]", "[\"r\",\"z\",6000]")

TEST(test_thread_with_x_by_hand) {
    machine(false);
    ready(THREAD15, HAND_THREAD);
    assert(cycle_start() == NULL);
    until(ELS_STATE_CYCLE_WAIT);
    assert(cyc().wait == CYCLE_WAIT_CLEAR);
    assert(cycle_start() == NULL);                    // is clear already
    until(ELS_STATE_CYCLE_WAIT);
    assert(cyc().wait == CYCLE_WAIT_DIAL);
    NEAR(z_mm(), 6.0, 0.011);
    assert(cycle_start() != NULL);                    // not at 9.700 yet
    double first = -1;
    for (int k = 0; k < 2; k++) {
        dial(k ? 9.4 : 9.7);
        assert(cycle_start() == NULL);
        while (z_mm() > 0) step1();
        double g = groove(1.5);
        if (first < 0) first = g;
        assert(apart(g, first) * 1.5 < 0.02);
        until(ELS_STATE_CYCLE_WAIT);
        assert(cyc().wait == CYCLE_WAIT_CLEAR);
        NEAR(z_mm(), -15.0, 0.011);
        assert(min_z > -15.02);
        assert(cycle_start() != NULL);                // still in the thread
        dial(11);
        assert(cycle_start() == NULL);
        if (k) break;
        until(ELS_STATE_CYCLE_WAIT);
        assert(cyc().wait == CYCLE_WAIT_PASS);
        assert(cycle_start() == NULL);
        until(ELS_STATE_CYCLE_WAIT);
    }
    until(ELS_STATE_IDLE);
    assert(cyc().done_id == 7 && !sim[AXIS_X].enabled && sim[AXIS_X].pos == 0);
}

TEST(test_repeat_by_hand_asks_for_the_dial_again) {
    machine(false);
    ready(THREAD15, HAND_THREAD);
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    dial(9.7);
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    dial(11);
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    assert(cyc().wait == CYCLE_WAIT_PASS);
    assert(cycle_repeat() == NULL);
    until(ELS_STATE_CYCLE_WAIT);
    assert(cyc().wait == CYCLE_WAIT_DIAL && cyc().block == 2);
}

TEST(test_x_creeping_in_holds) {
    machine(false);
    ready("", L("[\"k\",11000]", "[\"x\",9500,20]", "[\"c\",9500,-20000,200]", "[\"k\",11000]"));
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    dial(9.5);
    assert(cycle_start() == NULL);
    go(3000);
    assert(state() == ELS_STATE_CYCLE_RUN);
    dial(9.45);
    until(ELS_STATE_CYCLE_HOLD);
    assert(cyc().hold == CYCLE_HOLD_X_MOVED);
    assert(cycle_start() != NULL);
    dial(9.5);
    assert(cycle_start() == NULL);
    until(ELS_STATE_CYCLE_WAIT);
    NEAR(z_mm(), -20.0, 0.011);
}

TEST(test_hold_and_resume_a_cut) {
    machine(true);
    ready("", TURNING);
    cycle_start();
    while (z_mm() > -5) step1();
    send("{\"cmd\":\"feed_hold\"}\n");
    assert(state() == ELS_STATE_CYCLE_HOLD && cyc().hold == CYCLE_HOLD_OPERATOR);
    go(100);
    double at = z_mm();
    go(500);
    NEAR(z_mm(), at, 0.001);
    NEAR(x_mm(), 9.0, 0.011);
    send("{\"cmd\":\"resume\"}\n");
    until(ELS_STATE_CYCLE_WAIT);
    NEAR(min_z, -20.0, 0.011);
}

TEST(test_hold_in_a_thread_repeats_the_pass) {
    machine(true);
    ready(THREAD15, L("[\"r\",\"z\",6000]", "[\"w\",\"pass\",1]", "[\"r\",\"x\",9700]", "[\"t\",-15000,0,1300]", "[\"r\",\"z\",6000]"));
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    cycle_start();
    while (z_mm() > -5) step1();
    double first = groove(1.5);
    els_feed_hold();
    assert(state() == ELS_STATE_CYCLE_HOLD);
    step1();
    assert(cycle_start() != NULL);                    // X is still on its way out
    go(1000);
    NEAR(x_mm(), 11.0, 0.011);
    assert(z_mm() > -8);
    assert(cycle_start() == NULL);
    max_z = -1000;
    while (z_mm() < 5.9) step1();
    while (z_mm() > -5) step1();
    assert(apart(groove(1.5), first) * 1.5 < 0.02);
    until(ELS_STATE_IDLE);
    assert(min_z < -15.0);
}

TEST(test_hold_in_a_thread_by_hand_keeps_the_groove) {
    machine(false);
    ready(THREAD15, HAND_THREAD);
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    dial(9.7);
    cycle_start();
    while (z_mm() > -3) step1();
    double first = groove(1.5);
    els_feed_hold();
    go(777);
    double at = z_mm();
    assert(at < -3 && at > -5);
    assert(cycle_start() == NULL);
    while (z_mm() > -10) step1();
    assert(apart(groove(1.5), first) * 1.5 < 0.02);
    until(ELS_STATE_CYCLE_WAIT);
    NEAR(z_mm(), -15.0, 0.011);
}

TEST(test_stop_moves_clear) {
    machine(true);
    ready("", TURNING);
    cycle_start();
    while (z_mm() > -5) step1();
    send("{\"cmd\":\"cycle_stop\"}\n");
    assert(state() == ELS_STATE_CYCLE_STOP);
    until(ELS_STATE_IDLE);
    NEAR(x_mm(), 11.0, 0.011);                         // stock + 1 mm
    assert(z_mm() > -5.2 && cyc().done_id == 0);
    assert(!sim[AXIS_Z].enabled);

    machine(true);                                     // out of a thread
    ready(THREAD15, L("[\"r\",\"z\",6000]", "[\"r\",\"x\",9700]", "[\"t\",-15000,0,1300]"));
    cycle_start();
    while (z_mm() > -5) step1();
    els_disengage();
    until(ELS_STATE_IDLE);
    NEAR(x_mm(), 11.0, 0.011);
    assert(z_mm() > -8);

    machine(false);                                    // by hand it just stops
    ready(THREAD15, HAND_THREAD);
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    dial(9.7);
    cycle_start();
    while (z_mm() > -5) step1();
    cycle_stop();
    until(ELS_STATE_IDLE);
    assert(z_mm() > -7);
}

TEST(test_stop_while_waiting_holding_and_returning) {
    machine(true);
    ready("", TURNING);
    cycle_stop();
    assert(state() == ELS_STATE_IDLE);
    ready("", TURNING);
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    cycle_stop(); until(ELS_STATE_IDLE);

    machine(true);
    ready("", TURNING);
    cycle_start();
    while (z_mm() > -5) step1();
    els_feed_hold();
    go(200);
    cycle_stop(); until(ELS_STATE_IDLE);
    NEAR(x_mm(), 11.0, 0.011);

    machine(true);                                     // on the way back to the start
    ready("", TURNING);
    cycle_start();
    while (cyc().block != 3 || z_mm() < -18) step1();
    cycle_stop(); until(ELS_STATE_IDLE);
    assert(z_mm() < -14);
}

TEST(test_spindle_stops) {
    machine(true);
    ready("", TURNING);
    rpm = 0; go(5);
    assert(cycle_start() != NULL);                     // not turning
    rpm = 500; go(5);
    assert(cycle_start() != NULL);                     // not the speed that was checked
    rpm = 300; go(5);
    assert(cycle_start() == NULL);
    while (z_mm() > -5) step1();
    rpm = 0;
    go(1000);
    double at = z_mm();
    assert(state() == ELS_STATE_CYCLE_RUN);
    go(1500);
    assert(state() == ELS_STATE_CYCLE_HOLD && cyc().hold == CYCLE_HOLD_SPINDLE);
    NEAR(z_mm(), at, 0.001);
    assert(cycle_start() != NULL);
    rpm = 300; go(5);
    assert(cycle_start() == NULL);
    until(ELS_STATE_CYCLE_WAIT);
}

TEST(test_lost_screen_holds) {
    machine(true);
    ready("", TURNING);
    cycle_start();
    while (z_mm() > -3) step1();
    screen = false;
    go(1900);
    assert(state() == ELS_STATE_CYCLE_RUN);
    go(200);
    assert(state() == ELS_STATE_CYCLE_HOLD && cyc().hold == CYCLE_HOLD_SCREEN);
    els_button_cycle_start();                          // the button does not help
    assert(state() == ELS_STATE_CYCLE_HOLD);
    screen = true;
    go(50);
    els_button_cycle_start();
    assert(state() == ELS_STATE_CYCLE_RUN);
    until(ELS_STATE_CYCLE_WAIT);
}

TEST(test_backlash) {
    machine(true);
    config_set("z_backlash_mm", "0.12"); config_set("x_backlash_mm", "0.08");
    play_mm[0] = 0.12; play_mm[1] = 0.08;
    ready("", TURNING);
    cycle_start();
    until(ELS_STATE_CYCLE_WAIT);
    NEAR(min_x_inside, 9.0, 0.011);
    NEAR(min_z, -20.0, 0.011);
    NEAR(z_mm(), 2.0, 0.011);
    cycle_start();
    until(ELS_STATE_IDLE);
    NEAR(min_x_inside, 8.5, 0.011);

    // The thread meets the same groove although Z comes back every time
    machine(true);
    config_set("z_backlash_mm", "0.12");
    play_mm[0] = 0.12;
    ready(THREAD15, L("[\"r\",\"z\",6000]", "[\"r\",\"x\",9700]", "[\"t\",-15000,0,1300]", "[\"r\",\"z\",6000]",
                      "[\"r\",\"x\",9400]", "[\"t\",-15000,0,1600]", "[\"r\",\"z\",6000]"));
    cycle_start();
    double at[2];
    for (int k = 0; k < 2; k++) {
        while (cyc().block != 2 + 3 * k || z_mm() > -5) step1();
        double turns = spindle_pos / CPR + slid_mm[AXIS_Z] / 1.5;
        at[k] = turns - floor(turns);
    }
    assert(apart(at[0], at[1]) * 1.5 < 0.02);
}

TEST(test_wrong_position_holds) {
    machine(true);
    play_mm[0] = 0.12;                                 // backlash that is not in the settings
    ready("", TURNING);
    cycle_start();
    until(ELS_STATE_CYCLE_HOLD);
    assert(cyc().hold == CYCLE_HOLD_POSITION);
    assert(abs(cyc().off_z) > 30);
    assert(cycle_start() == NULL);                     // the operator accepts it
    go(10);
    assert(state() == ELS_STATE_CYCLE_RUN);
}

TEST(test_moved_since_the_check) {
    machine(true);
    ready("", TURNING);
    hand_mm[1] = -1.0; go(5);
    assert(cycle_start() != NULL);
    hand_mm[1] = 0; hand_mm[0] = -4; go(5);
    assert(cycle_start() != NULL);
    hand_mm[0] = 0; go(5);
    assert(cycle_start() == NULL);
}

TEST(test_alarm_ends_the_cycle) {
    machine(true);
    ready("", TURNING);
    cycle_start();
    while (z_mm() > -5) step1();
    scale_gain[0] = 0;                                 // the scale has died
    until(ELS_STATE_FAULT);
    assert(els_fsm_get_fault() == ELS_FAULT_SCALE_MISMATCH && !sim[AXIS_X].enabled);
    assert(cycle_start() != NULL);
    scale_gain[0] = 1;
    assert(els_reset_fault());
    go(10);
    assert(state() == ELS_STATE_IDLE && cycle_start() != NULL);
}

TEST(test_nothing_changes_under_a_cycle) {
    machine(true);
    ready("", TURNING);
    send("{\"cmd\":\"preset\",\"axis\":\"x\",\"value\":3}\n");
    send("{\"cmd\":\"zero\",\"axis\":\"z\"}\n");
    send("{\"cmd\":\"set_home\",\"axis\":\"z\"}\n");
    send("{\"cmd\":\"config_set\",\"key\":\"x_motor\",\"value\":\"false\"}\n");
    send("{\"cmd\":\"jog\",\"axis\":0,\"dir\":-1}\n");
    go(5);
    NEAR(x_mm(), 12.0, 0.011);
    NEAR(z_mm(), 2.0, 0.011);
    assert(config_get_all()->x_motor && state() == ELS_STATE_CYCLE_READY);
    assert(!els_fsm_park_core0());
    // Loading another one takes this one away
    send("{\"cmd\":\"cycle_begin\",\"id\":8,\"n\":1,\"box\":[0,1,0,1],\"stock\":[1,0]}\n");
    assert(state() == ELS_STATE_IDLE && cycle_start() != NULL);
}

TEST(test_facing_by_hand) {
    machine(false);
    ready("", L("[\"k\",11000]", "[\"r\",\"z\",-500]", "[\"x\",0,200]", "[\"k\",11000]", "[\"r\",\"z\",2000]"));
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    cycle_start(); until(ELS_STATE_CYCLE_WAIT);
    NEAR(z_mm(), -0.5, 0.011);
    dial(-0.15);
    assert(cycle_start() == NULL);
    until(ELS_STATE_CYCLE_WAIT);
    dial(10.99);
    assert(cycle_start() != NULL);                    // one count of the scale short
    dial(11.002);
    assert(cycle_start() == NULL);
    until(ELS_STATE_IDLE);
    NEAR(z_mm(), 2.0, 0.011);
}

TEST(test_rapid_beside_the_workpiece) {
    machine(true);
    hand_mm[1] = 2.0; hand_mm[0] = -12.0; go(5);       // radius 14, 10 mm behind the end
    ready("", L("[\"r\",\"x\",11000]", "[\"r\",\"z\",2000]", "[\"c\",9000,2000,200]"));
    refused("", L("[\"r\",\"x\",9900]", "[\"c\",9000,-10000,200]"), 0, "into the workpiece");
}

TEST(test_check_refuses) {
    machine(true);
    refused("", L("[\"r\",\"x\",9000]", "[\"r\",\"z\",-5000]"), 1, "into the workpiece");
    refused("", L("[\"r\",\"z\",-5000]", "[\"r\",\"x\",9000]"), 1, "into the workpiece");
    refused("", L("[\"r\",\"x\",9000]", "[\"c\",9000,-41000,200]"), 1, "outside the space");
    refused("", L("[\"r\",\"x\",15001]"), 0, "outside the space");
    refused("", L("[\"r\",\"x\",9000]", "[\"c\",9000,-5000,0]"), 1, "bad feed");
    refused("", L("[\"r\",\"x\",9000]", "[\"c\",8000,2000,5000]", "[\"c\",8000,-5000,5000]", "[\"c\",3000,-5000,5000]"), 1, "too fast");
    refused("", L("[\"r\",\"x\",9000]"), -1, "nothing to cut");
    refused("", L("[\"k\",11000]", "[\"r\",\"x\",9000]", "[\"c\",9000,-5000,200]"), -1, "both by hand and by motor");
    refused("", L("[\"q\",11000]", "[\"c\",12000,-5000,200]"), 0, "missing");
    refused(THREAD15, L("[\"r\",\"z\",1500]", "[\"t\",-5000,0,2000]"), 1, "too little room to catch up");
    refused(THREAD15, L("[\"r\",\"z\",6000]", "[\"t\",-39500,0,2000]"), 1, "too little room to stop");
    refused(THREAD15, L("[\"r\",\"z\",6000]", "[\"t\",7000,0,2000]"), 1, "wrong way");
    refused(",\"pitch\":15000,\"dir\":\"rh\",\"starts\":3", L("[\"r\",\"z\",6000]", "[\"t\",-5000,0,2000]"), 1, "that many starts");
    config_set("z_travel_min_mm", "-10");              // machine 0 is at readout 2
    refused("", L("[\"r\",\"x\",9000]", "[\"c\",9000,-9000,200]"), 1, "Z travel limits");
    config_set("z_travel_min_mm", "-1000");
    config_set("x_motor", "false");
    refused("", L("[\"r\",\"x\",9000]", "[\"c\",9000,-5000,200]"), -1, "needs a motor");

    setup_unhomed();
    refused("", L("[\"c\",0,-5000,200]"), -1, "machine zero");
}

int main(void) {
    printf("=== Cycle Tests ===\n");
    RUN(test_turning_with_x_motor);
    RUN(test_feed_is_per_turn);
    RUN(test_without_pauses);
    RUN(test_repeat_pass);
    RUN(test_taper);
    RUN(test_thread_with_x_motor);
    RUN(test_multi_start_uses_the_offset);
    RUN(test_thread_with_x_by_hand);
    RUN(test_repeat_by_hand_asks_for_the_dial_again);
    RUN(test_x_creeping_in_holds);
    RUN(test_hold_and_resume_a_cut);
    RUN(test_hold_in_a_thread_repeats_the_pass);
    RUN(test_hold_in_a_thread_by_hand_keeps_the_groove);
    RUN(test_stop_moves_clear);
    RUN(test_stop_while_waiting_holding_and_returning);
    RUN(test_spindle_stops);
    RUN(test_lost_screen_holds);
    RUN(test_backlash);
    RUN(test_wrong_position_holds);
    RUN(test_moved_since_the_check);
    RUN(test_alarm_ends_the_cycle);
    RUN(test_nothing_changes_under_a_cycle);
    RUN(test_facing_by_hand);
    RUN(test_rapid_beside_the_workpiece);
    RUN(test_check_refuses);
    printf("All cycle tests passed!\n\n");
    return 0;
}
