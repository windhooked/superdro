// A spindle, step generators and glass scales in virtual time, for tests that run the real
// motion code. Include once, after the headers of the modules under test.

#pragma GCC diagnostic ignored "-Wunused-function"   // no test needs all of it

#define LOOP_US     10        // one pass of the Core 0 loop
#define CPR         4000
#define FIFO        4
#define FIXED_CYC   503u      // step pulse + PIO overhead
#define LOW_CYC     310u      // shortest delay, for the pause after the pulse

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
static double play_mm[2], slid_mm[2];      // backlash, and where the slides are

static double slide_mm(stepper_axis_t a) {
    const machine_config_t *c = config_get_all();
    double motor = sim[a].pos / (double)(a == AXIS_Z ? c->z_steps_per_mm : c->x_steps_per_mm);
    double half = play_mm[a] / 2;
    if (slid_mm[a] < motor - half) slid_mm[a] = motor - half;
    if (slid_mm[a] > motor + half) slid_mm[a] = motor + half;
    return slid_mm[a];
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
    return stepper_push(a, p > FIXED_CYC + LOW_CYC ? p - FIXED_CYC : LOW_CYC);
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
    play_mm[0] = play_mm[1] = slid_mm[0] = slid_mm[1] = 0.0;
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

