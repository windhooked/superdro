#ifndef ENCODER_H
#define ENCODER_H

#include <stdint.h>

typedef struct {
    int32_t raw_count;
    float   position_mm;
} axis_position_t;

// Initialize PIO state machines for the X-axis and Z-axis scales (PIO0 SM1/SM2).
// The spindle encoder (PIO0 SM0) belongs to spindle.c.
void encoder_init(void);

// Read X-axis position
axis_position_t x_axis_read(void);

// Read Z-axis position (from scale)
axis_position_t z_axis_read(void);

// Raw scale counts since power-up, unaffected by zero and preset
int32_t x_axis_raw(void);
int32_t z_axis_raw(void);

// Zero an axis count
void x_axis_zero(void);
void z_axis_zero(void);

// Set axis to a preset value (in mm)
void x_axis_preset(float value_mm);
void z_axis_preset(float value_mm);

// Called periodically from Core 0 to drain the X/Z decoder FIFOs
void encoder_update(void);

#endif // ENCODER_H
