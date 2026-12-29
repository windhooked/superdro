// Glass scales for tests that link protocol.c or cycle.c but not encoder.c.
#include "config.h"
#include "encoder.h"

// Raw scale counts, set by tests that simulate a scale
int32_t _mock_x_raw, _mock_z_raw;
static float x_shift, z_shift;     // readout minus scale, mm

int32_t x_axis_raw(void) { return _mock_x_raw; }
int32_t z_axis_raw(void) { return _mock_z_raw; }

axis_position_t x_axis_read(void) {
    return (axis_position_t){ _mock_x_raw, (float)_mock_x_raw * config_get_all()->x_scale_resolution_mm + x_shift };
}
axis_position_t z_axis_read(void) {
    return (axis_position_t){ _mock_z_raw, (float)_mock_z_raw * config_get_all()->z_scale_resolution_mm + z_shift };
}
void x_axis_preset(float v) { x_shift = 0; x_shift = v - x_axis_read().position_mm; }
void z_axis_preset(float v) { z_shift = 0; z_shift = v - z_axis_read().position_mm; }
void x_axis_zero(void)      { x_axis_preset(0); }
void z_axis_zero(void)      { z_axis_preset(0); }
