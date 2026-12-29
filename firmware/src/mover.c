#include "mover.h"
#include <math.h>
#include "stepper.h"
#include "pico/stdlib.h"

#define SYS_HZ         125000000.0f
#define DIR_SETTLE_US  8u
#define SLOWEST        0.5f       // steps/s: below this the axis simply waits

void __not_in_flash_func(mover_start)(mover_t *m, int32_t dz, int32_t dx,
                                      const mover_limits_t *limits) {
    int32_t nz = dz < 0 ? -dz : dz, nx = dx < 0 ? -dx : dx;
    m->forward[AXIS_Z] = dz > 0;
    m->forward[AXIS_X] = dx > 0;
    m->lead  = nx > nz ? AXIS_X : AXIS_Z;
    m->other = nx > nz ? AXIS_Z : AXIS_X;
    m->n     = nx > nz ? nx : nz;
    m->m     = nx > nz ? nz : nx;
    m->done  = 0;
    m->err   = m->n / 2;

    m->v_max = limits->rate[m->lead];
    m->accel = limits->accel[m->lead];
    if (m->m > 0) {               // neither axis may be asked for more than it can do
        float share = (float)m->n / (float)m->m;
        float v = limits->rate[m->other] * share, a = limits->accel[m->other] * share;
        if (v < m->v_max) m->v_max = v;
        if (a < m->accel) m->accel = a;
    }
    m->v         = 0.0f;
    m->v_start   = sqrtf(2.0f * m->accel);
    m->dirs      = 0;
    m->dir_us    = time_us_32();
    m->step_us   = m->dir_us;
    m->period_us = 0;
}

// The other axis only counts when it takes part: during a thread's pull-out Z goes on
static bool __not_in_flash_func(steps_waiting)(const mover_t *m) {
    return !stepper_queue_empty(m->lead) || (m->m > 0 && !stepper_queue_empty(m->other));
}

static bool __not_in_flash_func(at_rest)(mover_t *m, uint32_t now) {
    if (steps_waiting(m)) {
        m->step_us = now;
        return false;
    }
    return now - m->step_us >= m->period_us;
}

// The next speed on the way to `want`, or to a stop at the end or on request.
static float __not_in_flash_func(next_speed)(const mover_t *m, float want, bool stop) {
    float v2 = m->v * m->v, da = 2.0f * m->accel;
    float slow = want < m->v_start ? want : m->v_start;   // reached within one step
    if (stop || (float)(m->n - m->done) * da <= v2) {
        float next = v2 > da ? sqrtf(v2 - da) : 0.0f;
        if (next >= m->v_start) return next;
        return stop ? 0.0f : slow;
    }
    if (want > m->v) {
        float up = sqrtf(v2 + da);
        return up < want ? up : want;
    }
    float down = v2 > da ? sqrtf(v2 - da) : 0.0f;
    return down > want ? down : want;
}

mover_result_t __not_in_flash_func(mover_step)(mover_t *m, int32_t pos[2], float want, bool stop) {
    uint32_t now = time_us_32();

    // The direction outputs only change between steps, with time on both sides
    if (m->dirs < 2) {
        if (m->n == 0) return MOVER_DONE;
        if (stop) return MOVER_STOPPED;
        if (steps_waiting(m)) m->dir_us = now;
        if (now - m->dir_us < DIR_SETTLE_US) return MOVER_MOVING;
        if (m->dirs == 0) {
            stepper_set_dir(m->lead, m->forward[m->lead]);
            if (m->m > 0) stepper_set_dir(m->other, m->forward[m->other]);
        }
        m->dirs++;
        m->dir_us = now;
        return MOVER_MOVING;
    }

    if (want > m->v_max) want = m->v_max;

    // On a slanted line a step of the other axis starts at once, so the leading axis must
    // not have more than one waiting
    unsigned int depth = m->m > 0 ? 1u : 2u;
    while (m->done < m->n && STEPPER_FIFO_DEPTH - stepper_fifo_free(m->lead) < depth) {
        float v = next_speed(m, want, stop);
        if (v < SLOWEST) {
            m->v = 0.0f;
            break;
        }
        uint32_t period = (uint32_t)(SYS_HZ / v);
        bool also = m->err + m->m >= m->n;
        if (also && !stepper_queue_empty(m->other)) break;     // never lose one
        if (!stepper_push_period(m->lead, period)) break;
        pos[m->lead] += m->forward[m->lead] ? 1 : -1;
        m->err += m->m;
        if (also) {
            m->err -= m->n;
            stepper_push_period(m->other, period - period / 4u);
            pos[m->other] += m->forward[m->other] ? 1 : -1;
        }
        m->v = v;
        m->done++;
        m->step_us   = now;
        m->period_us = period / 125u;
    }

    bool rest = at_rest(m, now);
    if (m->done == m->n) return rest ? MOVER_DONE : MOVER_MOVING;
    if (stop && m->v == 0.0f) return rest ? MOVER_STOPPED : MOVER_MOVING;
    // Waiting for the spindle: it starts again from standstill
    if (rest && now - m->step_us > 2u * m->period_us + 1000u) m->v = 0.0f;
    return MOVER_MOVING;
}
