// Stub axis functions for tests that link protocol.c but not encoder.c.
#include <stdint.h>
#include <stdbool.h>

// Raw scale counts, set by tests that simulate a scale
int32_t _mock_x_raw, _mock_z_raw;
int32_t x_axis_raw(void)          { return _mock_x_raw; }
int32_t z_axis_raw(void)          { return _mock_z_raw; }

void    x_axis_zero(void)         {}
void    z_axis_zero(void)         {}
void    x_axis_preset(float v)    { (void)v; }
void    z_axis_preset(float v)    { (void)v; }
int32_t x_axis_read(void)         { return 0; }
int32_t z_axis_read(void)         { return 0; }
