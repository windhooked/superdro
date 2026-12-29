#include "spindle.h"
#include "pins.h"
#include "config.h"
#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/clocks.h"
#include "quadrature.pio.h"

#define SPINDLE_RING_SIZE   256u
#define SYS_HZ              125000000u
#define RATE_EMA_SHIFT      3u          // alpha = 1/8

// DMA ring — must be aligned to its own byte size for ring-wrap to work
static uint32_t g_ring[SPINDLE_RING_SIZE] __attribute__((aligned(SPINDLE_RING_SIZE * 4)));
static uint32_t g_rhead = 0;
static int      g_dma_ch = -1;
static uint     g_pio_offset = 0;

// Spindle state
static volatile int32_t  g_count     = 0;
static volatile int8_t   g_direction = 0;
static volatile uint32_t g_rate_eps  = 0;   // edges/sec EMA

// Index tracking
static uint8_t  g_prev_i           = 0;
static bool     g_index_latched    = false;
static bool     g_index_fault_flag = false;
static bool     g_index_ref_valid  = false;
static int32_t  g_index_ref        = 0;     // count at the first index of this check
static int32_t  g_index_last       = 0;     // count at the last good index, or at the start
static int8_t   g_edge_dir         = 0;     // direction of the last edge

// Multi-start sync
static bool     g_waiting_index  = false;
static bool     g_waiting_offset = false;
static uint32_t g_offset_pulses  = 0;
static int32_t  g_offset_target  = 0;     // count at which the thread starts

// Rate measurement
static uint32_t g_last_update_us = 0;
static uint32_t g_edges_since_last = 0;

// The index must come at the same count every revolution, whatever the speed.
// Counting from the first one also catches slow loss of counts.
static void __not_in_flash_func(check_index)(int32_t cpr) {
    // Going backwards, the other end of the pulse is seen
    if (g_edge_dir <= 0) return;
    if (!g_index_ref_valid) {
        g_index_ref_valid = true;
        g_index_ref       = g_count;
    }
    int32_t off = (int32_t)((uint32_t)g_count - (uint32_t)g_index_ref) % cpr;
    if (off < 0) off += cpr;
    if (off > cpr / 2) off = cpr - off;

    int32_t tolerance = cpr / 100 > 8 ? cpr / 100 : 8;
    if (off > tolerance) g_index_fault_flag = true;
    else                 g_index_last = g_count;
}

void spindle_init(void) {
    const machine_config_t *cfg = config_get_all();

    g_pio_offset = pio_add_program(pio0, &quadrature_3pin_program);
    quadrature_3pin_program_init(pio0, 0, g_pio_offset, PIN_SPINDLE_A);

    g_dma_ch = dma_claim_unused_channel(true);

    dma_channel_config dc = dma_channel_get_default_config(g_dma_ch);
    channel_config_set_transfer_data_size(&dc, DMA_SIZE_32);
    channel_config_set_read_increment(&dc, false);
    channel_config_set_write_increment(&dc, true);
    channel_config_set_ring(&dc, true, 10);  // wrap write addr at 2^10 = 1024 bytes
    channel_config_set_dreq(&dc, DREQ_PIO0_RX0);

    dma_channel_configure(
        g_dma_ch, &dc,
        g_ring,
        &pio0_hw->rxf[0],
        0xFFFFFFFFu,  // continuous
        true
    );

    g_last_update_us = time_us_32();
    (void)cfg;
}

static inline uint32_t __not_in_flash_func(ring_write_idx)(void) {
    uint32_t waddr = dma_hw->ch[g_dma_ch].write_addr;
    return (waddr - (uint32_t)(uintptr_t)g_ring) / sizeof(uint32_t);
}

int32_t __not_in_flash_func(spindle_update)(void) {
    uint32_t widx  = ring_write_idx() & (SPINDLE_RING_SIZE - 1);
    uint32_t now   = time_us_32();
    int32_t  delta = 0;
    int32_t  cpr   = (int32_t)config_get_all()->spindle_counts_per_rev;

    // 8x8 LUT for 4x quadrature decode on bits [1:0]
    static const int8_t lut[4][4] = {
        { 0, +1, -1,  0},
        {-1,  0,  0, +1},
        {+1,  0,  0, -1},
        { 0, -1, +1,  0},
    };

    static uint8_t prev_ab = 0;

    while (g_rhead != widx) {
        uint32_t word  = g_ring[g_rhead];
        g_rhead = (g_rhead + 1) & (SPINDLE_RING_SIZE - 1);

        uint8_t new3   = (uint8_t)(word & 0x07);
        uint8_t new_ab = new3 & 0x03;
        uint8_t new_i  = (new3 >> 2) & 0x01;

        // Quadrature decode
        int8_t d = lut[prev_ab][new_ab];
        if (d != 0) {
            g_count += d;
            g_edge_dir = d;
            delta   += d;
            g_edges_since_last++;

            // Count offset edges for multi-start sync
            if (g_waiting_offset && g_count == g_offset_target) {
                g_waiting_offset = false;
                g_index_latched  = true;
            }
        }

        // Index pulse detection (rising edge of I)
        if (new_i && !g_prev_i) {
            if (cpr > 0) check_index(cpr);

            if (g_waiting_index && g_edge_dir > 0) {
                g_waiting_index = false;
                if (g_offset_pulses == 0) {
                    g_index_latched = true;
                } else {
                    g_waiting_offset = true;
                    g_offset_target  = g_count + (int32_t)g_offset_pulses;
                }
            }
        }

        g_prev_i = new_i;
        prev_ab  = new_ab;
    }

    // Missing index: a turn and a half without one
    if (cpr > 0 && (int32_t)((uint32_t)g_count - (uint32_t)g_index_last) > cpr + cpr / 2) {
        g_index_fault_flag = true;
    }

    // Update direction
    if (delta > 0)       g_direction = +1;
    else if (delta < 0)  g_direction = -1;
    else if (g_edges_since_last == 0) g_direction = 0;

    // Update rate EMA once per call
    uint32_t dt_us = now - g_last_update_us;
    if (dt_us > 0 && g_edges_since_last > 0) {
        uint32_t current_eps = (uint32_t)((uint64_t)g_edges_since_last * 1000000u / dt_us);
        g_rate_eps = g_rate_eps
            - (g_rate_eps >> RATE_EMA_SHIFT)
            + (current_eps >> RATE_EMA_SHIFT);
        g_edges_since_last = 0;
        g_last_update_us   = now;
    } else if (dt_us > 500000u) {
        // Spindle stopped: decay to zero
        g_rate_eps         = g_rate_eps >> 1;
        g_last_update_us   = now;
        g_edges_since_last = 0;
        g_direction        = 0;
    }

    return delta;
}

int32_t __not_in_flash_func(spindle_read_count)(void) {
    return g_count;
}

uint32_t __not_in_flash_func(spindle_read_rate_eps)(void) {
    return g_rate_eps;
}

int8_t __not_in_flash_func(spindle_direction)(void) {
    return g_direction;
}

bool __not_in_flash_func(spindle_index_latched)(void) {
    return g_index_latched;
}

void __not_in_flash_func(spindle_index_latch_clear)(void) {
    g_index_latched = false;
}

void __not_in_flash_func(spindle_index_check_start)(void) {
    g_index_fault_flag = false;
    g_index_ref_valid  = false;
    g_index_last       = g_count;
}

bool __not_in_flash_func(spindle_index_fault)(void) {
    return g_index_fault_flag;
}

void __not_in_flash_func(spindle_arm_start_offset)(uint32_t pulses) {
    g_waiting_index  = true;
    g_waiting_offset = false;
    g_offset_pulses  = pulses;
    g_index_latched  = false;
    spindle_index_check_start();
}

float spindle_read_rpm(void) {
    if (g_rate_eps == 0) return 0.0f;
    const machine_config_t *cfg = config_get_all();
    return (float)g_rate_eps * 60.0f / (float)cfg->spindle_counts_per_rev;
}
