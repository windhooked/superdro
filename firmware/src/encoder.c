#include <math.h>
#include "encoder.h"
#include "config.h"
#include "pins.h"
#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "quadrature.pio.h"

static PIO pio = pio0;
static uint sm_x_axis  = 1;
static uint sm_z_axis  = 2;

static volatile int32_t x_count;
static volatile int32_t x_offset;      // for zero/preset
static volatile int32_t z_count;
static volatile int32_t z_offset;      // for zero/preset

void encoder_init(void) {
    // Load the quadrature PIO program
    uint offset = pio_add_program(pio, &quadrature_program);

    // SM 1: X-axis scale on GP5/GP6
    quadrature_program_init(pio, sm_x_axis, offset, PIN_X_SCALE_A);

    // SM 2: Z-axis scale on GP20/GP21
    quadrature_program_init(pio, sm_z_axis, offset, PIN_Z_SCALE_A);

    x_offset = 0;
    z_offset = 0;
}

void encoder_update(void) {
    // Read raw counts from PIO FIFOs (non-blocking)
    x_count = quadrature_get_count(pio, sm_x_axis);
    z_count = quadrature_get_count(pio, sm_z_axis);
}

int32_t __not_in_flash_func(x_axis_raw)(void) {
    return x_count;
}

int32_t __not_in_flash_func(z_axis_raw)(void) {
    return z_count;
}

axis_position_t x_axis_read(void) {
    const machine_config_t *cfg = config_get_all();
    int32_t adjusted = x_count - x_offset;
    float mm = (float)adjusted * cfg->x_scale_resolution_mm;
    return (axis_position_t){
        .raw_count = adjusted,
        .position_mm = mm,
    };
}

void x_axis_zero(void) {
    x_offset = x_count;
}

void x_axis_preset(float value_mm) {
    const machine_config_t *cfg = config_get_all();
    if (cfg->x_scale_resolution_mm > 0.0f) {
        int32_t target_counts = (int32_t)lroundf(value_mm / cfg->x_scale_resolution_mm);
        x_offset = x_count - target_counts;
    }
}

axis_position_t z_axis_read(void) {
    const machine_config_t *cfg = config_get_all();
    int32_t adjusted = z_count - z_offset;
    float mm = (float)adjusted * cfg->z_scale_resolution_mm;
    return (axis_position_t){
        .raw_count = adjusted,
        .position_mm = mm,
    };
}

void z_axis_zero(void) {
    z_offset = z_count;
}

void z_axis_preset(float value_mm) {
    const machine_config_t *cfg = config_get_all();
    if (cfg->z_scale_resolution_mm > 0.0f) {
        int32_t target_counts = (int32_t)lroundf(value_mm / cfg->z_scale_resolution_mm);
        z_offset = z_count - target_counts;
    }
}
