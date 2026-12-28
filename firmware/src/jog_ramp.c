#include "jog_ramp.h"
#include <math.h>
#include "pico/stdlib.h"

#define SYS_HZ         125000000.0f
#define Q              8
#define MAX_PERIOD     2500000.0f    // slowest first step: 20 ms

// Step-period recurrence for constant acceleration (D. Austin, "Generate
// stepper-motor speed profiles in real time"):
//   speeding up:  p -= 2p / (4n + 1)
//   slowing down: p += 2p / (4n - 1)
// n is v^2 / 2a in steps, so it is also the distance needed to stop.

bool jog_ramp_start(jog_ramp_t *r, float max_rate, float accel) {
    r->phase = JOG_RAMP_IDLE;
    if (!(max_rate > 0.0f) || !(accel > 0.0f)) return false;

    float first = 0.676f * SYS_HZ * sqrtf(2.0f / accel);
    uint32_t n = 1;
    if (first > MAX_PERIOD) {
        // Very gentle acceleration: begin part-way up the ramp
        first = MAX_PERIOD;
        float v = SYS_HZ / first;
        n = (uint32_t)(v * v / (2.0f * accel));
        if (n < 1) n = 1;
    }
    float min = SYS_HZ / max_rate;
    if (min < 1.0f) min = 1.0f;
    if (min > MAX_PERIOD) min = MAX_PERIOD;
    if (first < min) first = min;

    r->n             = n;
    r->period_q8     = (uint32_t)(first * (float)(1u << Q));
    r->min_period_q8 = (uint32_t)(min * (float)(1u << Q));
    r->started       = false;
    r->phase         = JOG_RAMP_ACCEL;
    return true;
}

void __not_in_flash_func(jog_ramp_stop)(jog_ramp_t *r) {
    if (r->phase == JOG_RAMP_IDLE) return;
    // Nothing issued yet: there is nothing to slow down
    r->phase = r->started ? JOG_RAMP_DECEL : JOG_RAMP_IDLE;
}

uint32_t __not_in_flash_func(jog_ramp_next)(jog_ramp_t *r) {
    switch (r->phase) {
    case JOG_RAMP_IDLE:
        return 0;

    case JOG_RAMP_ACCEL:
        if (!r->started) {
            r->started = true;
            break;
        }
        {
            uint32_t next = r->period_q8 - 2u * r->period_q8 / (4u * r->n + 1u);
            if (next <= r->min_period_q8) {
                r->period_q8 = r->min_period_q8;
                r->phase     = JOG_RAMP_CRUISE;
            } else {
                r->period_q8 = next;
                r->n++;
            }
        }
        break;

    case JOG_RAMP_CRUISE:
        break;

    case JOG_RAMP_DECEL:
        if (r->n <= 1u) {
            r->phase = JOG_RAMP_IDLE;
            return 0;
        }
        r->period_q8 += 2u * r->period_q8 / (4u * r->n - 1u);
        r->n--;
        break;
    }
    return r->period_q8 >> Q;
}
