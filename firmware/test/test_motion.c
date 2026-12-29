// Motion tests for jog, feed hold and resume. The real FSM, ramp, engine and
// protocol code runs against a simulated spindle and step generator in virtual
// time, so speeds, distances and thread phase can be measured.

#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "els.h"
#include "els_fsm.h"
#include "protocol.h"
#include "stepper.h"
#include "travel.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/flash.h"

#define TEST(name) static void name(void)
#define RUN(name) do { printf("  " #name "..."); name(); printf(" OK\n"); } while(0)

#define LOOP_US     10        // one pass of the Core 0 loop
#define CPR         4000
#define FIFO        4
#define FIXED_CYC   315u      // step pulse + PIO overhead

// ---- Simulated step generator ----

typedef struct {
    double   queue[FIFO];     // period of each waiting step, us
    int      count;
    double   busy_until;
    bool     dir, enabled;
    int32_t  pos;             // steps actually made
    double   last_step, prev_step;
    double   max_rate;        // steps/s
    int      steps_while_disabled;
    double   sum, sum_sq;     // step intervals, for statistics
    int      n;
    double   shortest;
} sim_axis_t;

static sim_axis_t sim[AXIS_COUNT];

// ---- Simulated glass scales (Z and X) ----

extern int32_t _mock_x_raw, _mock_z_raw;   // mock_encoder.c

static double hand_mm[2];                  // moved by hand, not by the motor
static double scale_gain[2] = {1.0, 1.0};  // -1 reversed, 0 dead or not coupled

static double slide_mm(stepper_axis_t a) {
    const machine_config_t *c = config_get_all();
    return sim[a].pos / (double)(a == AXIS_Z ? c->z_steps_per_mm : c->x_steps_per_mm);
}
static void scales_update(void) {
    const machine_config_t *c = config_get_all();
    _mock_z_raw = (int32_t)floor((hand_mm[0] + scale_gain[0] * slide_mm(AXIS_Z)) / (double)c->z_scale_resolution_mm);
    _mock_x_raw = (int32_t)floor((hand_mm[1] + scale_gain[1] * slide_mm(AXIS_X)) / (double)c->x_scale_resolution_mm);
}

static void sim_run(void) {
    double now = (double)_mock_time_us;
    for (int a = 0; a < AXIS_COUNT; a++) {
        sim_axis_t *x = &sim[a];
        while (x->count > 0 && x->busy_until <= now) {
            double t = x->busy_until > x->last_step ? x->busy_until : now;
            if (now - t > LOOP_US) t = now;       // generator had been idle
            if (!x->enabled && a != AXIS_C) x->steps_while_disabled++;
            x->pos += x->dir ? 1 : -1;
            if (x->last_step > 0) {
                double rate = 1e6 / (t - x->last_step);
                if (rate > x->max_rate) x->max_rate = rate;
            }
            if (x->last_step > 0) {
                double d = t - x->last_step;
                x->sum += d; x->sum_sq += d * d; x->n++;
                if (x->n == 1 || d < x->shortest) x->shortest = d;
            }
            x->prev_step  = x->last_step;
            x->last_step  = t;
            x->busy_until = t + x->queue[0];
            memmove(x->queue, x->queue + 1, sizeof(double) * (FIFO - 1));
            x->count--;
        }
    }
    scales_update();
}

bool stepper_push(stepper_axis_t a, uint32_t d) {
    if (sim[a].count >= FIFO) return false;
    sim[a].queue[sim[a].count++] = ((double)d + FIXED_CYC) / 125.0;
    return true;
}
bool stepper_push_period(stepper_axis_t a, uint32_t p) {
    return stepper_push(a, p > FIXED_CYC ? p - FIXED_CYC : 0);
}
bool stepper_queue_empty(stepper_axis_t a)      { return sim[a].count == 0; }
uint stepper_fifo_free(stepper_axis_t a)        { return (uint)(FIFO - sim[a].count); }
void stepper_stop(stepper_axis_t a)             { sim[a].count = 0; }
void stepper_enable(stepper_axis_t a, bool e)   { sim[a].enabled = e; }
void stepper_set_dir(stepper_axis_t a, bool f) {
    if (f != sim[a].dir) {
        assert(sim[a].count == 0);                                   // no queued steps
        assert((double)_mock_time_us - sim[a].last_step >= 5.0 || sim[a].last_step == 0);
    }
    sim[a].dir = f;
}
static void stats_reset(stepper_axis_t a) { sim[a].sum = sim[a].sum_sq = 0; sim[a].n = 0; }
static double stats_variation(stepper_axis_t a) {
    double m = sim[a].sum / sim[a].n;
    double var = sim[a].sum_sq / sim[a].n - m * m;
    return var > 0 ? sqrt(var) / m : 0;
}

// ---- Simulated spindle ----

static double  rpm, spindle_pos;
static double  shake;                      // vibration, counts either way at 90 Hz
static int32_t spindle_cnt;
static double  spindle_t;
static bool    idx_armed, idx_latched;
static double  rate_bias = 1.0, rate_noise;   // error in the measured speed

int32_t spindle_update(void) {
    double now = (double)_mock_time_us;
    spindle_pos += rpm / 60e6 * CPR * (now - spindle_t);
    spindle_t = now;
    int32_t before = spindle_cnt;
    spindle_cnt = (int32_t)floor(spindle_pos + shake * sin(now * 90 * 6.2831853e-6));
    if (idx_armed && spindle_cnt / CPR > before / CPR) { idx_latched = true; idx_armed = false; }
    return spindle_cnt - before;
}
int32_t  spindle_read_count(void)               { return spindle_cnt; }
uint32_t spindle_read_rate_eps(void) {
    double r = rate_noise * ((rand() % 2001) - 1000) / 1000.0;
    return (uint32_t)(fabs(rpm) / 60.0 * CPR * rate_bias * (1.0 + r));
}
float    spindle_read_rpm(void)                 { return (float)rpm; }
int8_t   spindle_direction(void)                { return rpm > 0 ? 1 : 0; }
bool     spindle_index_latched(void)            { return idx_latched; }
void     spindle_index_latch_clear(void)        { idx_latched = false; }
static bool idx_fault;
static uint32_t armed_offset;
bool     spindle_index_fault(void)              { return idx_fault; }
void     spindle_index_check_start(void)        { idx_fault = false; }
void     spindle_arm_start_offset(uint32_t p)   { armed_offset = p; idx_armed = true; idx_latched = false; idx_fault = false; }
void     spindle_init(void)                     {}

// ---- Inter-core FIFO ----

static volatile uint32_t fifo_word;
static volatile bool     fifo_full;
static int      fifo_pushes;
bool     multicore_fifo_rvalid(void)            { return fifo_full; }
uint32_t multicore_fifo_pop_blocking(void)      { fifo_full = false; return fifo_word; }
void     multicore_fifo_push_blocking(uint32_t w) { fifo_word = w; fifo_full = true; fifo_pushes++; }

// ---- Helpers ----

// Steps made in the direction of the thread: right-hand ones run toward negative Z
static int32_t along(void) {
    return els_get_left_hand() ? sim[AXIS_Z].pos : -sim[AXIS_Z].pos;
}

static void tick(void) {
    _mock_time_us += LOOP_US;
    sim_run();
    els_update();
}
static void run_ms(double ms) {
    for (int i = 0; i < (int)(ms * 1000 / LOOP_US); i++) tick();
}
static void run_until_idle(void) {
    for (int i = 0; i < 1000000 && els_get_state() != ELS_STATE_IDLE; i++) tick();
    assert(els_get_state() == ELS_STATE_IDLE);
}
static void send(const char *line) {
    _mock_rx_input = line;
    protocol_process_rx();
}
static float speed_mm_s(stepper_axis_t a, double ms) {
    int32_t from = sim[a].pos;
    run_ms(ms);
    float per_mm = a == AXIS_Z ? config_get_all()->z_steps_per_mm : config_get_all()->x_steps_per_mm;
    return (float)abs(sim[a].pos - from) / per_mm / (float)(ms / 1000.0);
}

static void setup_unhomed(void) {
    memset(_mock_flash, 0xFF, sizeof(_mock_flash));
    config_load();
    memset(sim, 0, sizeof(sim));
    hand_mm[0] = hand_mm[1] = 0.0;
    scale_gain[0] = scale_gain[1] = 1.0;
    rate_bias = 1.0; rate_noise = 0; srand(1); idx_fault = false;
    rpm = 0; shake = 0; idx_armed = idx_latched = false; fifo_full = false;
    spindle_t = (double)_mock_time_us;
    _mock_core_num = 0;
    els_init();
    protocol_init();
    scales_update();
}

// Homed, with the limits out of the way
static void setup(void) {
    setup_unhomed();
    config_set("z_travel_min_mm", "-1000"); config_set("z_travel_max_mm", "1000");
    config_set("x_travel_min_mm", "-1000"); config_set("x_travel_max_mm", "1000");
    assert(travel_set_home(AXIS_Z, 0.0f) && travel_set_home(AXIS_X, 0.0f));
}

// Homed at 0 with Z travel -30..+20 mm
static void setup_limits(void) {
    setup();
    config_set("z_travel_min_mm", "-30"); config_set("z_travel_max_mm", "20");
}

// ---- Jog ----

TEST(test_jog_reaches_configured_speed_and_no_more) {
    setup();
    assert(els_jog_start(AXIS_Z, 1, 2000));
    run_ms(250);
    float half = speed_mm_s(AXIS_Z, 20);          // 100 mm/s^2: about 26 mm/s here
    assert(fabsf(half - 26.0f) < 1.5f);
    run_ms(500);
    assert(fabsf(speed_mm_s(AXIS_Z, 100) - 50.0f) < 0.5f);
    assert(sim[AXIS_Z].max_rate < 50.0 * config_get_all()->z_steps_per_mm * 1.01);
}

TEST(test_jog_stop_ramps_down) {
    setup();
    els_jog_start(AXIS_Z, 1, 5000);
    run_ms(1000);
    int32_t at_stop = sim[AXIS_Z].pos;
    els_jog_stop(AXIS_Z);
    run_until_idle();
    // v^2 / 2a = 50^2 / 200 = 12.5 mm
    float mm = (float)(sim[AXIS_Z].pos - at_stop) / config_get_all()->z_steps_per_mm;
    assert(fabsf(mm - 12.5f) < 0.3f);
    // ended slowly rather than cutting off
    assert(sim[AXIS_Z].last_step - sim[AXIS_Z].prev_step > 1000.0);
}

TEST(test_jog_makes_every_counted_step) {
    setup();
    els_jog_start(AXIS_Z, -1, 700);
    run_until_idle();
    run_ms(50);
    assert(sim[AXIS_Z].pos < 0);
    assert(els_status_read()->z_pos_steps == sim[AXIS_Z].pos);
    assert(sim[AXIS_Z].steps_while_disabled == 0);
    assert(!sim[AXIS_Z].enabled);
}

TEST(test_jog_uses_config_changes) {
    setup();
    config_set("z_max_speed_mm_s", "10");
    els_jog_start(AXIS_Z, 1, 2000);
    run_ms(500);
    assert(fabsf(speed_mm_s(AXIS_Z, 200) - 10.0f) < 0.2f);
}

TEST(test_jog_x_and_c) {
    setup();
    els_jog_start(AXIS_X, 1, 2000);
    run_ms(1000);
    assert(fabsf(speed_mm_s(AXIS_X, 100) - 20.0f) < 0.5f);   // its own speed
    els_jog_stop(AXIS_X);
    run_until_idle();
    assert(sim[AXIS_Z].pos == 0);

    assert(els_jog_start(AXIS_C, 1, 2000));
    run_ms(1500);
    assert(sim[AXIS_C].max_rate < config_get_all()->c_max_step_rate * 1.01);
    els_jog_stop(AXIS_C);
    run_until_idle();
}

TEST(test_jog_stops_when_not_renewed) {
    setup();
    send("{\"cmd\":\"jog\",\"axis\":0,\"dir\":1}\n");   // default 250 ms
    run_ms(240);
    assert(els_fsm_jogging(AXIS_Z, true));
    run_until_idle();
    float mm = (float)sim[AXIS_Z].pos / config_get_all()->z_steps_per_mm;
    assert(fabsf(mm - 6.25f) < 0.3f);                  // up and down again: a*t^2
}

TEST(test_jog_continues_while_renewed) {
    setup();
    for (int i = 0; i < 20; i++) {
        send("{\"cmd\":\"jog\",\"axis\":\"z\",\"dir\":1}\n");
        run_ms(100);
    }
    assert(fabsf(speed_mm_s(AXIS_Z, 50) - 50.0f) < 1.0f);
    // A repeat that arrives after the stop does not start it again
    els_jog_stop(AXIS_Z);
    assert(!els_jog_start(AXIS_Z, 1, 250));
    run_until_idle();
}

TEST(test_jog_rejects_bad_requests) {
    setup();
    send("{\"cmd\":\"jog\",\"axis\":3,\"dir\":1}\n");
    send("{\"cmd\":\"jog\",\"axis\":-1,\"dir\":1}\n");
    send("{\"cmd\":\"jog\",\"axis\":\"q\",\"dir\":1}\n");
    send("{\"cmd\":\"jog\",\"dir\":1}\n");
    send("{\"cmd\":\"jog\",\"axis\":0}\n");
    assert(els_get_state() == ELS_STATE_IDLE);
    config_set("z_accel_mm_s2", "0");
    assert(!els_jog_start(AXIS_Z, 1, 250));
    assert(els_get_state() == ELS_STATE_IDLE);
    assert(!sim[AXIS_Z].enabled);

    setup();
    send("{\"cmd\":\"jog\",\"axis\":\"x\",\"dir\":1}\n");
    assert(els_fsm_jogging(AXIS_X, true));
    assert(!els_jog_start(AXIS_X, -1, 250));           // no reversing on the fly
    assert(!els_jog_start(AXIS_Z, 1, 250));
}

// ---- Feed hold ----

TEST(test_feed_hold_and_disengage_stop_a_jog) {
    for (int i = 0; i < 2; i++) {
        setup();
        els_jog_start(AXIS_Z, 1, 5000);
        run_ms(600);
        if (i == 0) els_feed_hold(); else els_disengage();
        run_ms(600);
        assert(els_get_state() == ELS_STATE_IDLE);
        int32_t p = sim[AXIS_Z].pos;
        run_ms(200);
        assert(sim[AXIS_Z].pos == p);
    }
}

TEST(test_feed_hold_stops_feed_and_resumes) {
    setup();
    rpm = 300;
    assert(els_start_feed(100, 1, 1));
    run_ms(1000);
    int32_t p = sim[AXIS_Z].pos;
    assert(p > 50);

    els_feed_hold();
    assert(els_get_state() == ELS_STATE_FEED_HOLD);
    run_ms(500);
    int32_t held = sim[AXIS_Z].pos;
    assert(held - p <= FIFO);
    run_ms(2000);
    assert(sim[AXIS_Z].pos == held);
    assert(els_status_read()->z_pos_steps == held);

    els_resume();
    assert(els_get_state() == ELS_STATE_FEED_ENGAGED);
    run_ms(1000);
    assert(abs((sim[AXIS_Z].pos - held) - p) <= 2);    // same distance as the first second
}

TEST(test_feed_hold_disarms_thread) {
    setup();
    rpm = 60;
    els_set_pitch(1.0f);
    assert(els_engage());
    assert(els_get_state() == ELS_STATE_THREADING_ARMED);
    els_feed_hold();
    run_ms(2500);
    assert(els_get_state() == ELS_STATE_IDLE);
    assert(sim[AXIS_Z].pos == 0);
}

TEST(test_feed_hold_stops_indexing) {
    setup();
    assert(els_index_to(900));
    run_ms(100);
    els_feed_hold();
    run_ms(100);
    assert(els_get_state() == ELS_STATE_IDLE);
    int32_t p = sim[AXIS_C].pos;
    run_ms(500);
    assert(sim[AXIS_C].pos == p);
}

// Resume at many different moments: the tool must always meet the same groove,
// i.e. Z must lag the spindle by a whole number of leads.
TEST(test_thread_resumes_in_same_groove) {
    for (int trial = 0; trial < 12; trial++) {
        setup();
        rpm = 120;
        els_set_pitch(1.0f);
        assert(els_engage());
        while (els_get_state() != ELS_STATE_THREADING_ENGAGED) tick();
        run_ms(700 + trial * 37);

        double per_count = 1000.0 / 6.0 / CPR;         // Z steps per spindle count
        double offset = along() - spindle_cnt * per_count;

        els_feed_hold();
        run_ms(130 + trial * 91);
        int32_t held = sim[AXIS_Z].pos;
        run_ms(60);
        assert(sim[AXIS_Z].pos == held);

        els_resume();
        assert(els_get_state() == ELS_STATE_THREADING_HOLD);
        while (els_get_state() != ELS_STATE_THREADING_ENGAGED) tick();
        run_ms(900);
        assert(els_get_state() == ELS_STATE_THREADING_ENGAGED);

        double lag = offset - (along() - spindle_cnt * per_count);
        double leads = lag / (CPR * per_count);
        assert(leads > 0.5);
        assert(fabs(leads - round(leads)) * 1.0 < 0.015);   // mm at 1 mm lead
    }
}

TEST(test_resume_waits_for_a_stopped_spindle) {
    setup();
    rpm = 120;
    els_set_pitch(1.0f);
    els_engage();
    while (els_get_state() != ELS_STATE_THREADING_ENGAGED) tick();
    run_ms(500);
    els_feed_hold();
    run_ms(20);
    rpm = 0;
    int32_t held = along();
    els_resume();
    run_ms(1000);
    assert(els_get_state() == ELS_STATE_THREADING_HOLD && along() == held);
    rpm = 120;
    run_ms(600);
    assert(els_get_state() == ELS_STATE_THREADING_ENGAGED && along() > held);
}

// ---- Slowing down ----

// After a stop command: the axis must slow down within the acceleration and come to rest
// from a low speed, in the distance that takes
static void assert_slows_down(stepper_axis_t a, double mm_s) {
    double per_mm = 1000.0 / 6.0;
    if (a == AXIS_X) per_mm = (double)config_get_all()->x_steps_per_mm;
    double acc = 100.0 * per_mm, v = 0, prev_t = sim[a].last_step;
    int32_t from = sim[a].pos, pos = from;
    double quiet_since = (double)_mock_time_us;
    while ((double)_mock_time_us - quiet_since < 50000) {
        tick();
        if (sim[a].pos == pos) continue;
        assert(abs(sim[a].pos - pos) == 1);
        double now = 1e6 / (sim[a].last_step - prev_t);
        // Up to 4 queued steps keep the old speed. Times are only known to 10 us
        double blur = now * now * 2.0 * LOOP_US / 1e6;
        if (v > 0) assert(now < v + 2 * blur && v * v - now * now < 2.0 * acc * 1.1 + 4 * v * blur);
        v = now; pos = sim[a].pos; prev_t = sim[a].last_step;
        quiet_since = (double)_mock_time_us;
    }
    assert(v < 1.8 * sqrt(2.0 * acc));     // the last interval is the period of the step before
    double mm = abs(pos - from) / per_mm, want = mm_s * mm_s / 200.0;
    assert(mm > want * 0.95 - 0.03 && mm < want * 1.05 + 5.0 / per_mm);
    assert(sim[a].steps_while_disabled == 0);
}

TEST(test_feed_and_thread_slow_down) {
    for (int mode = 0; mode < 4; mode++) for (int hold = 0; hold < 2; hold++) {
        setup();
        config_set("x_max_speed_mm_s", "50");
        stepper_axis_t a = mode == 1 ? AXIS_X : AXIS_Z;
        double mm_s = 20.0;
        rpm = 800;
        if (mode < 2) assert(els_start_feed(1500, mode == 0 ? 1 : 2, -1));
        else { els_set_left_hand(mode == 3); assert(els_set_pitch(1.5f) && els_engage()); }
        run_ms(1300);
        els_state_t moving = els_get_state();
        if (hold) els_feed_hold(); else els_disengage();
        if (hold) assert(els_get_state() == (mode < 2 ? ELS_STATE_FEED_HOLD : ELS_STATE_THREADING_HOLD));
        else {
            assert(els_get_state() == moving);             // not idle while it moves
            assert(!els_engage() && !els_jog_start(AXIS_Z, 1, 100));
            els_feed_hold(); els_resume();                 // cannot undo it
        }
        assert_slows_down(a, mm_s);
        assert(els_get_state() == (hold ? (mode < 2 ? ELS_STATE_FEED_HOLD : ELS_STATE_THREADING_HOLD)
                                        : ELS_STATE_IDLE));
        assert(sim[a].enabled == hold);                    // a hold keeps the torque on
        const els_status_t *st = els_status_read();
        assert((a == AXIS_Z ? st->z_pos_steps : st->x_pos_steps) == sim[a].pos);
        if (hold) { els_disengage(); assert(els_get_state() == ELS_STATE_IDLE && !sim[a].enabled); }
    }
}

// Hold at speed, also during the run-in, and resume at once or later: always the same groove
TEST(test_fast_hold_keeps_the_groove) {
    static const double speed[] = {150, 450, 800};
    for (int trial = 0; trial < 36; trial++) {
        setup();
        els_set_left_hand(trial & 1);
        double lead = 1.5 * 1000 / 6.0;
        rpm = speed[trial % 3];
        assert(els_set_pitch(1.5f) && els_engage());
        while (els_get_state() == ELS_STATE_THREADING_ARMED) tick();
        int32_t index = spindle_cnt / CPR * CPR;
        run_ms(trial < 12 ? 20 + trial * 9.3 : 900 + trial * 17.7);
        els_feed_hold();
        run_ms(trial % 4 * 61.7);
        els_resume();
        assert(els_fsm_resume_pending());
        for (int i = 0; i < 200000 && els_get_state() == ELS_STATE_THREADING_HOLD; i++) tick();
        run_ms(1100);
        assert(els_get_state() == ELS_STATE_THREADING_ENGAGED);
        double leads = ((spindle_pos - index) / CPR * lead - along()) / lead;
        assert(leads > 0.5);
        double off = (leads - round(leads)) * 1.5;         // mm
        assert(off > -0.007 && off < 0.013);
    }
}

TEST(test_stop_near_a_limit_does_not_cross_it) {
    for (int hold = 0; hold < 2; hold++) {
        setup_limits();
        rpm = 800;
        assert(els_set_pitch(1.5f) && els_engage());       // 20 mm/s needs 2 mm to stop
        while (slide_mm(AXIS_Z) > -29.0) tick();
        if (hold) els_feed_hold(); else els_disengage();
        run_ms(500);
        assert(els_get_state() == (hold ? ELS_STATE_THREADING_HOLD : ELS_STATE_IDLE));
        assert(slide_mm(AXIS_Z) >= -30.0 && slide_mm(AXIS_Z) < -29.9);
    }
}

// The axis waits for a stopped spindle, whatever speed it had before
TEST(test_stopping_at_rest_does_not_move) {
    for (int hold = 0; hold < 2; hold++) for (int feed = 0; feed < 2; feed++) {
        setup();
        rpm = 800;
        if (feed) assert(els_start_feed(1500, 1, -1));
        else      assert(els_set_pitch(1.5f) && els_engage());
        run_ms(1200);
        rpm = 0;
        run_ms(100);
        int32_t p = sim[AXIS_Z].pos;
        if (hold) els_feed_hold(); else els_disengage();
        assert(hold || els_get_state() == ELS_STATE_IDLE);
        run_ms(100);
        assert(sim[AXIS_Z].pos == p);
    }
}

TEST(test_commands_while_slowing_down) {
    // A feed resumes once it has stopped
    setup();
    rpm = 800;
    assert(els_start_feed(1500, 1, -1));
    run_ms(1000);
    els_feed_hold();
    run_ms(20);
    els_resume();
    assert(els_get_state() == ELS_STATE_FEED_HOLD && els_fsm_resume_pending());
    run_ms(100);
    els_feed_hold();                                       // changed our mind
    run_ms(500);
    assert(els_get_state() == ELS_STATE_FEED_HOLD);
    els_resume();
    run_ms(1000);
    assert(els_get_state() == ELS_STATE_FEED_ENGAGED);

    // A hold can be turned into a release on the way
    els_feed_hold();
    run_ms(20);
    int32_t p = sim[AXIS_Z].pos;
    els_disengage();
    run_until_idle();
    assert(p - sim[AXIS_Z].pos > 200 && sim[AXIS_Z].steps_while_disabled == 0);
}

// ---- Following the spindle ----

static int32_t index_cnt;      // spindle count at the index where the thread began

static void engage_thread(float pitch, double speed) {
    rpm = speed;
    assert(els_set_pitch(pitch));
    assert(els_engage());
    while (els_get_state() == ELS_STATE_THREADING_ARMED) tick();
    index_cnt = spindle_cnt / CPR * CPR;
}
// Steps the axis is behind the thread, at 1000 steps per 6 mm
static double thread_lag(float pitch) {
    return (spindle_pos - index_cnt) * pitch * 1000.0 / 6.0 / CPR - along();
}

TEST(test_thread_locks_on_at_any_speed) {
    static const float  pitch[] = {0.5f, 1.5f, 3.0f};
    static const double speed[] = {30, 240, 500, 900};
    static const double bias[]  = {1.0, 1.03, 0.97};
    for (int p = 0; p < 3; p++) for (int s = 0; s < 4; s++) for (int b = 0; b < 3; b++) {
        double v = pitch[p] * speed[s] / 60.0;             // mm/s
        if (v > 42.0) continue;
        setup();
        rate_bias  = bias[b];
        rate_noise = b ? 0.10 : 0.0;
        engage_thread(pitch[p], speed[s]);
        while (els_get_state() == ELS_STATE_THREADING_ENGAGED &&
               fabs(slide_mm(AXIS_Z)) < 4.0 * v * v / 100.0 + 0.5) tick();
        stats_reset(AXIS_Z);
        for (int i = 0; i < 50000; i++) {
            tick();
            assert(els_get_state() == ELS_STATE_THREADING_ENGAGED);
            double lag = thread_lag(pitch[p]);
            assert(lag > -1.0 && lag < 5.0);               // 0.03 mm
        }
        assert(sim[AXIS_Z].n < 10 || stats_variation(AXIS_Z) < 0.06);
    }
}

TEST(test_run_in_keeps_to_the_acceleration) {
    setup();
    engage_thread(1.5f, 800);                              // 20 mm/s, 100 mm/s^2
    float prev = 0, top = 0;
    for (int i = 0; i < 60; i++) {
        float v = speed_mm_s(AXIS_Z, 10);
        assert(fabsf(v - prev) < 1.0f * 1.3f + 0.6f);      // 1 mm/s per 10 ms, +-1 step
        if (v > top) top = v;
        prev = v;
    }
    assert(top > 21.0f && top < 40.0f);                    // ran faster to catch up
    assert(fabsf(prev - 20.0f) < 0.7f);
}

// Passes at different speeds must cut the same groove once in step
TEST(test_passes_at_different_speeds_share_the_groove) {
    static const double speed[] = {100, 300, 600, 900};
    for (int s = 0; s < 4; s++) for (int left = 0; left < 2; left++) {
        setup();
        els_set_left_hand(left);
        engage_thread(1.5f, speed[s]);
        run_ms(1200);
        double lag = thread_lag(1.5f);
        assert(lag > -0.5 && lag < 2.0);                   // steps of 6 um
    }
}

TEST(test_too_fast_is_refused_before_moving) {
    setup();
    engage_thread(3.0f, 1000);                             // 50 mm/s: no room to catch up
    run_ms(10);
    assert(els_get_state() == ELS_STATE_FAULT && els_fsm_get_fault() == ELS_FAULT_RATE_EXCEEDED);
    assert(sim[AXIS_Z].pos == 0);
}

TEST(test_spindle_speed_changes_while_threading) {
    setup();
    engage_thread(1.5f, 300);
    run_ms(500);
    for (int i = 0; i < 400; i++) { rpm = 300 + i; run_ms(1); }      // up to 700 in 0.4 s
    assert(els_get_state() == ELS_STATE_THREADING_ENGAGED);
    for (int i = 0; i < 1800; i++) { rpm = 700 - i * 0.35; run_ms(1); }
    assert(els_get_state() == ELS_STATE_THREADING_ENGAGED);
    rpm = 0;
    run_ms(200);
    assert(fabs(thread_lag(1.5f)) <= 1.0);
}

TEST(test_losing_step_after_lock_faults) {
    setup();
    config_set("z_accel_mm_s2", "5");
    engage_thread(1.5f, 60);
    run_ms(2000);
    assert(els_get_state() == ELS_STATE_THREADING_ENGAGED);
    rpm = 400;                                             // far quicker than the axis can follow
    run_ms(1000);
    assert(els_fsm_get_fault() == ELS_FAULT_BACKLOG);
}

TEST(test_feed_follows_reversal) {
    for (int dir = -1; dir <= 1; dir += 2) {
        setup();
        rpm = 600;
        assert(els_start_feed(1000, 1, (int8_t)dir));
        int32_t start = spindle_cnt;
        run_ms(500);
        for (int i = 0; i < 1200; i++) { rpm = 600 - i; for (int k = 0; k < 40; k++) tick(); }
        run_ms(500);
        rpm = 0;
        run_ms(100);
        assert(els_get_state() == ELS_STATE_FEED_ENGAGED);
        double want = (spindle_cnt - start) * 1000.0 / 6.0 / CPR;
        assert(fabs(sim[AXIS_Z].pos * dir - want) <= 1.5);
    }
}

// Carriage travel per spindle turn must be the pitch, whatever the drive
static void assert_pitch(double pitch) {
    while (els_get_state() == ELS_STATE_THREADING_ARMED) tick();
    int32_t from = spindle_cnt / CPR * CPR;
    run_ms(6000);
    assert(els_get_state() == ELS_STATE_THREADING_ENGAGED);
    double turns = (double)(spindle_pos - from) / CPR;
    assert(turns > 15);
    double step = 1.0 / (double)config_get_all()->z_steps_per_mm;
    assert(fabs((els_get_left_hand() ? 1 : -1) * slide_mm(AXIS_Z) - turns * pitch) < 2.0 * step + 1e-4 * turns);
    els_disengage();
    run_until_idle();
}

TEST(test_pitch_is_right_with_any_belt) {
    static const char *belt[] = {"1", "2", "0.5", "1.5", "3.3333", "1.63636"};
    for (int i = 0; i < 6; i++) for (int path = 0; path < 2; path++) {
        setup();
        config_set("z_belt_ratio", belt[i]);
        rpm = 180;
        if (path == 0) send("{\"cmd\":\"arm\",\"pitch\":1.25}\n");
        else { assert(els_set_pitch(1.25f)); assert(els_engage()); }
        assert(els_get_state() == ELS_STATE_THREADING_ARMED);
        assert_pitch(1.25);
    }
}

TEST(test_changed_drive_settings_count_at_once) {
    setup();
    rpm = 180;
    assert(els_arm_pitch(1.25f, 1, 0));
    assert_pitch(1.25);
    memset(sim, 0, sizeof(sim));
    config_set("z_belt_ratio", "2");
    config_set("z_leadscrew_pitch_mm", "5");
    scales_update();
    assert(els_engage());                  // e.g. the button, same pitch
    assert_pitch(1.25);
    assert(config_get_all()->thread_table_count == 1);
}

TEST(test_engage_repeats_the_same_start) {
    setup();
    rpm = 180;
    assert(els_arm_pitch(1.0f, 4, 3));
    assert(armed_offset == 3 * CPR / 4);
    els_disengage();
    assert(els_engage());
    assert(armed_offset == 3 * CPR / 4);
    els_disengage();
    assert(els_set_pitch(1.5f) && els_engage());
    assert(armed_offset == 0);
}

TEST(test_index_fault_stops_the_thread) {
    for (int held = 0; held < 2; held++) {
        setup();
        engage_thread(1.0f, 120);
        run_ms(500);
        if (held) els_feed_hold();
        idx_fault = true;
        if (held) els_resume();            // must not carry on in the wrong groove
        run_ms(1100);
        assert(els_fsm_get_fault() == ELS_FAULT_INDEX_LOST);
    }
}

// Direction may only change with the queue empty and clear of a step pulse, which
// stepper_set_dir() above checks
TEST(test_sudden_reversal_never_misdirects_a_step) {
    for (int trial = 0; trial < 40; trial++) {
        setup();
        rpm = 900;
        assert(els_start_feed(1000, 1, trial & 1 ? 1 : -1));
        int32_t start = spindle_cnt;
        run_ms(3 + trial * 1.37);          // also while catching up, with steps queued
        rpm = -900;
        run_ms(400);
        assert(els_get_state() == ELS_STATE_FEED_ENGAGED);
        double want = (spindle_cnt - start) * 1000.0 / 6.0 / CPR;
        assert(fabs(sim[AXIS_Z].pos * (trial & 1 ? 1 : -1) - want) < 5.0);
    }
}

TEST(test_feed_command) {
    static const struct { const char *line; int z, x; } k[] = {
        {"{\"cmd\":\"feed\",\"um_rev\":200}\n",                          -1,  0},
        {"{\"cmd\":\"feed\",\"um_rev\":200,\"dir\":1}\n",                1,  0},
        {"{\"cmd\":\"feed\",\"um_rev\":200,\"axes\":2}\n",               0, -1},
        {"{\"cmd\":\"feed\",\"um_rev\":200,\"axes\":3,\"dir\":1}\n",     1,  1},
        {"{\"cmd\":\"feed\",\"um_rev\":200,\"axes\":3,\"dir\":-1}\n",   -1, -1},
        {"{\"cmd\":\"feed\",\"um_rev\":200,\"dir\":0}\n",                0,  0},
        {"{\"cmd\":\"feed\",\"um_rev\":200,\"axes\":4}\n",               0,  0},
        {"{\"cmd\":\"feed\",\"um_rev\":70000}\n",                         0,  0},
    };
    for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        setup();
        rpm = 300;
        send(k[i].line);
        assert((els_get_state() == ELS_STATE_FEED_ENGAGED) == (k[i].z || k[i].x));
        if (k[i].z || k[i].x) send(k[1].line);   // refused: already feeding
        run_ms(2000);                      // 10 turns, 2 mm
        assert(fabs(slide_mm(AXIS_Z) - 2.0 * k[i].z) < 0.03);
        assert(fabs(slide_mm(AXIS_X) - 2.0 * k[i].x) < 0.03);
    }
}

// ---- Travel limits ----

// ---- Vibration ----

// Run, checking that the thread carries on and the axis never steps back
static void run_threading(double ms) {
    for (int i = 0; i < (int)(ms * 1000 / LOOP_US); i++) {
        int32_t pos = along();
        tick();
        assert(els_get_state() == ELS_STATE_THREADING_ENGAGED);
        assert(along() >= pos);
    }
}

TEST(test_vibration_does_not_stop_a_thread) {
    setup();
    shake = 15;                             // 30 counts from end to end, 40 allowed
    spindle_pos = spindle_cnt + 2000;
    spindle_update();
    assert(els_set_pitch(1.5f) && els_engage());
    run_ms(300);                            // armed, spindle not turning
    assert(els_get_state() == ELS_STATE_THREADING_ARMED);

    for (rpm = 5; els_get_state() == ELS_STATE_THREADING_ARMED;) tick();
    index_cnt = spindle_cnt / CPR * CPR;
    run_threading(2000);
    rpm = 0;    run_threading(500);         // stopped in mid thread
    rpm = 60;   run_threading(3000);
    rpm = 0; shake = 0; run_threading(100);
    double ahead = 15 * 1.5 * 1000 / 6.0 / CPR;
    assert(thread_lag(1.5f) > -1.0 - ahead && thread_lag(1.5f) < 5.0);
}

TEST(test_hold_while_behind_keeps_the_groove) {
    setup();
    engage_thread(3.0f, 60);
    run_ms(1500);
    rpm = 0;           run_threading(50);
    spindle_pos -= 30; run_threading(1);    // rocks back, not a reversal
    els_feed_hold();
    assert(els_get_state() == ELS_STATE_THREADING_HOLD);
    rpm = 60;
    run_ms(2300);
    els_resume();
    for (int i = 0; i < 200000 && els_get_state() == ELS_STATE_THREADING_HOLD; i++) tick();
    run_threading(1000);
    double lead = 500.0;                    // steps
    double off  = fmod(thread_lag(3.0f) + 10.0, lead) - 10.0;
    assert(off > -1.0 && off < 2.0);        // 30 counts are 3.75 steps
}

TEST(test_reversal_still_stops_a_thread) {
    for (int engaged = 0; engaged < 2; engaged++) {
        setup();
        if (engaged) { engage_thread(1.5f, 60); run_ms(500); }
        else         { assert(els_set_pitch(1.5f) && els_engage()); }
        rpm = 0;   run_ms(20);
        int32_t pos = sim[AXIS_Z].pos, cnt = spindle_cnt;
        rpm = -60;
        for (int i = 0; i < 10000 && els_get_state() != ELS_STATE_FAULT; i++) tick();
        assert(els_get_state() == ELS_STATE_FAULT);
        assert(els_fsm_get_fault() == ELS_FAULT_REVERSAL);
        assert(cnt - spindle_cnt <= CPR / 100 + 2);
        assert(sim[AXIS_Z].pos == pos);
    }
}

// ---- Engage command ----

TEST(test_engage_command) {
    setup();
    send("{\"cmd\":\"engage\"}\n");
    assert(els_get_state() == ELS_STATE_IDLE);          // no pitch yet

    send("{\"cmd\":\"set_pitch\",\"pitch\":1.5,\"dir\":\"rh\"}\n");
    send("{\"cmd\":\"engage\",\"dir\":\"rh\"}\n");
    assert(els_get_state() == ELS_STATE_THREADING_ARMED);
    send("{\"cmd\":\"disengage\"}\n");                 // cancelled before the index
    assert(els_get_state() == ELS_STATE_IDLE);

    send("{\"cmd\":\"engage\"}\n");
    rpm = 200;
    run_ms(1000);
    assert(els_get_state() == ELS_STATE_THREADING_ENGAGED && sim[AXIS_Z].pos < 0);
    send("{\"cmd\":\"disengage\"}\n");
    run_until_idle();
}

// Right-hand threads run toward the chuck (negative Z), left-hand ones away from it, also
// just after moving the other way
TEST(test_thread_direction) {
    static const char *arm[] = {"{\"cmd\":\"arm\",\"pitch\":1.5}\n",
                                "{\"cmd\":\"arm\",\"pitch\":1.5,\"dir\":\"rh\"}\n",
                                "{\"cmd\":\"arm\",\"pitch\":1.5,\"dir\":\"lh\"}\n"};
    for (int i = 0; i < 3; i++) {
        int dir = i == 2 ? 1 : -1;
        setup();
        assert(els_jog_start(AXIS_Z, -dir, 100));
        run_until_idle();
        int32_t from = sim[AXIS_Z].pos;
        rpm = 120;
        send(arm[i]);
        while (els_get_state() == ELS_STATE_THREADING_ARMED) tick();
        while (els_get_state() == ELS_STATE_THREADING_ENGAGED && (sim[AXIS_Z].pos - from) * dir < 500) {
            tick();
            assert((sim[AXIS_Z].pos - from) * dir >= 0);
        }
        assert(els_get_state() == ELS_STATE_THREADING_ENGAGED);
    }
}

TEST(test_direction_commands) {
    setup();
    send("{\"cmd\":\"set_pitch\",\"dir\":\"lh\"}\n");       // before any pitch
    assert(els_get_left_hand() && els_get_pitch() == 0.0f);
    send("{\"cmd\":\"set_pitch\",\"pitch\":1.5}\n");         // keeps the hand
    assert(els_get_left_hand() && els_get_pitch() == 1.5f);
    send("{\"cmd\":\"set_pitch\",\"pitch\":2.0,\"dir\":\"up\"}\n");
    assert(els_get_left_hand() && els_get_pitch() == 1.5f);
    send("{\"cmd\":\"engage\",\"dir\":\"rh\"}\n");
    assert(!els_get_left_hand() && els_get_state() == ELS_STATE_THREADING_ARMED);
    send("{\"cmd\":\"set_pitch\",\"dir\":\"lh\"}\n");       // not while armed
    assert(!els_get_left_hand());
}

TEST(test_jog_stops_inside_the_limits) {
    for (int dir = -1; dir <= 1; dir += 2) {
        setup_limits();
        double limit = dir > 0 ? 20.0 : -30.0;
        assert(els_jog_start(AXIS_Z, dir, 60000));
        run_until_idle();
        assert(els_fsm_get_fault() == ELS_FAULT_NONE);
        double short_by = (limit - slide_mm(AXIS_Z)) * dir;
        assert(short_by >= 0.0 && short_by < 0.1);
        assert(sim[AXIS_Z].last_step - sim[AXIS_Z].prev_step > 1000.0);   // slowed down first

        // No further out, but back in is allowed
        int32_t p = sim[AXIS_Z].pos;
        assert(!els_jog_start(AXIS_Z, dir, 250));
        run_ms(100);
        assert(sim[AXIS_Z].pos == p);
        assert(els_jog_start(AXIS_Z, -dir, 250));
        run_until_idle();
        assert((sim[AXIS_Z].pos - p) * dir < 0);
    }
}

TEST(test_limits_follow_moves_by_hand) {
    setup_limits();
    hand_mm[0] = 12.0;                     // carriage pushed toward the limit
    scales_update();
    els_jog_start(AXIS_Z, 1, 60000);
    run_until_idle();
    assert(fabs(12.0 + slide_mm(AXIS_Z) - 20.0) < 0.1);

    hand_mm[0] += 5.0;                     // and past it
    scales_update();
    assert(!els_jog_start(AXIS_Z, 1, 250));
    assert(els_jog_start(AXIS_Z, -1, 250));
    run_until_idle();
}

TEST(test_feed_faults_before_crossing) {
    setup_limits();
    rpm = 600;
    assert(els_start_feed(500, 1, 1));     // 5 mm/s
    run_ms(3900);
    assert(els_get_state() == ELS_STATE_FEED_ENGAGED);
    run_ms(400);
    assert(els_get_state() == ELS_STATE_FAULT && els_fsm_get_fault() == ELS_FAULT_SOFT_LIMIT);
    assert(slide_mm(AXIS_Z) <= 20.0 && slide_mm(AXIS_Z) > 19.8);
    int32_t p = sim[AXIS_Z].pos;
    run_ms(500);
    assert(sim[AXIS_Z].pos == p && !sim[AXIS_Z].enabled);

    // Reset and drive away again
    els_reset_fault();
    assert(els_get_state() == ELS_STATE_IDLE);
    assert(els_jog_start(AXIS_Z, -1, 250));
    run_until_idle();
}

TEST(test_thread_faults_before_crossing) {
    for (int left = 0; left < 2; left++) {
        double limit = left ? 20.0 : 30.0; // either way from 0
        setup_limits();
        rpm = 120;
        els_set_left_hand(left);
        els_set_pitch(1.0f);               // 2 mm/s
        assert(els_engage());
        for (int i = 0; i < 1800000 && els_get_state() != ELS_STATE_FAULT; i++) tick();
        assert(els_fsm_get_fault() == ELS_FAULT_SOFT_LIMIT);
        double mm = slide_mm(AXIS_Z) * (left ? 1 : -1);
        assert(mm <= limit && mm > limit - 0.2);
    }
}

TEST(test_bad_scale_faults) {
    double gains[] = {-1.0, 0.0, 0.5};     // reversed, dead, wrong resolution
    for (int g = 0; g < 3; g++) {
        setup_limits();
        scale_gain[0] = gains[g];
        els_jog_start(AXIS_Z, 1, 60000);
        for (int i = 0; i < 1000000 && els_get_state() == ELS_STATE_JOG; i++) tick();
        assert(els_fsm_get_fault() == ELS_FAULT_SCALE_MISMATCH);
        assert(slide_mm(AXIS_Z) < 5.0);

        setup_limits();
        scale_gain[0] = gains[g];
        rpm = 600;
        els_start_feed(500, 1, 1);
        run_ms(1500);
        assert(els_fsm_get_fault() == ELS_FAULT_SCALE_MISMATCH);
    }
}

TEST(test_small_scale_error_is_accepted) {
    setup();
    scale_gain[0] = 0.98;
    els_jog_start(AXIS_Z, 1, 3000);
    run_until_idle();
    assert(els_fsm_get_fault() == ELS_FAULT_NONE && slide_mm(AXIS_Z) > 100.0);
}

TEST(test_unhomed_jog_is_slow_and_has_no_limits) {
    setup_unhomed();
    assert(!travel_homed(AXIS_Z));
    config_set("z_travel_max_mm", "2");
    els_jog_start(AXIS_Z, 1, 60000);
    run_ms(500);
    assert(fabsf(speed_mm_s(AXIS_Z, 200) - 5.0f) < 0.1f);
    run_ms(1000);
    assert(els_get_state() == ELS_STATE_JOG && slide_mm(AXIS_Z) > 5.0);
    els_jog_stop(AXIS_Z);
    run_until_idle();
}

TEST(test_set_home_command) {
    setup_unhomed();
    hand_mm[0] = 3.0;
    scales_update();
    send("{\"cmd\":\"set_home\",\"axis\":\"c\"}\n");
    send("{\"cmd\":\"set_home\"}\n");
    assert(!travel_homed(AXIS_Z) && !travel_homed(AXIS_X));
    send("{\"cmd\":\"set_home\",\"axis\":\"z\",\"pos\":-7.5}\n");
    assert(travel_homed(AXIS_Z) && !travel_homed(AXIS_X));
    assert(fabsf(travel_position_mm(AXIS_Z) + 7.5f) < 0.006f);

    els_jog_start(AXIS_Z, 1, 5000);        // refused while moving
    run_ms(300);
    float before = travel_position_mm(AXIS_Z);
    send("{\"cmd\":\"set_home\",\"axis\":\"z\"}\n");
    assert(fabsf(travel_position_mm(AXIS_Z) - before) < 0.001f);
}

// ---- Buttons ----

TEST(test_buttons) {
    setup();
    rpm = 300;
    els_start_feed(100, 1, 1);
    run_ms(100);
    els_button_feed_hold();
    assert(els_get_state() == ELS_STATE_FEED_HOLD);
    els_button_feed_hold();
    run_ms(20);                                        // the last step has to finish
    assert(els_get_state() == ELS_STATE_FEED_ENGAGED);
    els_button_feed_hold();
    els_button_engage();                               // release from hold
    run_ms(20);
    assert(els_get_state() == ELS_STATE_IDLE);

    els_jog_start(AXIS_Z, 1, 5000);
    run_ms(200);
    els_button_feed_hold();
    run_until_idle();

    els_button_feed_hold();                            // nothing moving: no effect
    assert(els_get_state() == ELS_STATE_IDLE);

    els_set_pitch(1.0f);
    els_button_engage();
    assert(els_get_state() == ELS_STATE_THREADING_ARMED);
    while (els_get_state() != ELS_STATE_THREADING_ENGAGED) tick();
    els_button_feed_hold();
    els_button_feed_hold();
    assert(els_fsm_resume_pending());
    els_button_feed_hold();                            // third press: stay held
    assert(!els_fsm_resume_pending());
}

// ---- Commands from the protocol core ----

static void core0_pass(void) {
    _mock_core_num = 0;
    tick();
    _mock_core_num = 1;
}

TEST(test_core1_commands_run_on_core0) {
    setup();
    _mock_core_num = 1;
    _mock_busy_wait_hook = core0_pass;
    fifo_pushes = 0;
    assert(els_jog_start(AXIS_Z, 1, 1000));
    assert(fifo_pushes == 1 && !fifo_full);
    els_feed_hold();
    assert(fifo_pushes == 2);
    assert(!els_fsm_jogging(AXIS_Z, true));

    // Core 0 not running: give up instead of hanging
    _mock_busy_wait_hook = NULL;
    els_disengage();
    fifo_full = false;
    _mock_core_num = 0;
}

static volatile bool core0_quit;
static void *core0_thread(void *arg) {
    (void)arg;
    while (!core0_quit) els_update();
    return NULL;
}
static void nap(void) { usleep(10); }

// The two cores as real threads: Core 0 must wait while flash is written
TEST(test_core0_parks_for_flash_writes) {
    setup();
    _mock_core_num = 1;
    _mock_busy_wait_hook = nap;
    core0_quit = false;
    pthread_t t;
    pthread_create(&t, NULL, core0_thread, NULL);
    for (int i = 0; i < 20; i++) {
        assert(els_fsm_park_core0());
        int32_t reads = spindle_cnt;
        rpm = 6000; _mock_time_us += 10000;     // would be seen if Core 0 ran
        usleep(500);
        assert(spindle_cnt == reads);
        els_fsm_release_core0();
        usleep(500);
        assert(spindle_cnt != reads);
        rpm = 0;
    }
    assert(els_start_feed(100, 1, 1));          // refused while engaged
    assert(!els_fsm_park_core0());
    core0_quit = true;
    pthread_join(t, NULL);
    _mock_busy_wait_hook = NULL;
    fifo_full = false;
    _mock_core_num = 0;
}

int main(void) {
    printf("Motion tests:\n");
    RUN(test_jog_reaches_configured_speed_and_no_more);
    RUN(test_jog_stop_ramps_down);
    RUN(test_jog_makes_every_counted_step);
    RUN(test_jog_uses_config_changes);
    RUN(test_jog_x_and_c);
    RUN(test_jog_stops_when_not_renewed);
    RUN(test_jog_continues_while_renewed);
    RUN(test_jog_rejects_bad_requests);
    RUN(test_feed_hold_and_disengage_stop_a_jog);
    RUN(test_feed_hold_stops_feed_and_resumes);
    RUN(test_feed_hold_disarms_thread);
    RUN(test_feed_hold_stops_indexing);
    RUN(test_thread_resumes_in_same_groove);
    RUN(test_resume_waits_for_a_stopped_spindle);
    RUN(test_feed_and_thread_slow_down);
    RUN(test_fast_hold_keeps_the_groove);
    RUN(test_stop_near_a_limit_does_not_cross_it);
    RUN(test_stopping_at_rest_does_not_move);
    RUN(test_commands_while_slowing_down);
    RUN(test_thread_locks_on_at_any_speed);
    RUN(test_run_in_keeps_to_the_acceleration);
    RUN(test_passes_at_different_speeds_share_the_groove);
    RUN(test_too_fast_is_refused_before_moving);
    RUN(test_spindle_speed_changes_while_threading);
    RUN(test_losing_step_after_lock_faults);
    RUN(test_feed_follows_reversal);
    RUN(test_feed_command);
    RUN(test_pitch_is_right_with_any_belt);
    RUN(test_changed_drive_settings_count_at_once);
    RUN(test_engage_repeats_the_same_start);
    RUN(test_index_fault_stops_the_thread);
    RUN(test_sudden_reversal_never_misdirects_a_step);
    RUN(test_vibration_does_not_stop_a_thread);
    RUN(test_hold_while_behind_keeps_the_groove);
    RUN(test_reversal_still_stops_a_thread);
    RUN(test_engage_command);
    RUN(test_thread_direction);
    RUN(test_direction_commands);
    RUN(test_jog_stops_inside_the_limits);
    RUN(test_limits_follow_moves_by_hand);
    RUN(test_feed_faults_before_crossing);
    RUN(test_thread_faults_before_crossing);
    RUN(test_bad_scale_faults);
    RUN(test_small_scale_error_is_accepted);
    RUN(test_unhomed_jog_is_slow_and_has_no_limits);
    RUN(test_set_home_command);
    RUN(test_buttons);
    RUN(test_core1_commands_run_on_core0);
    RUN(test_core0_parks_for_flash_writes);
    printf("All motion tests passed!\n\n");
    return 0;
}
