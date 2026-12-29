#ifndef MOCK_PICO_STDLIB_H
#define MOCK_PICO_STDLIB_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

// Pico SDK uses 'uint' throughout
typedef unsigned int uint;

// Flash placement attribute — no-op on host
#ifndef __not_in_flash_func
#define __not_in_flash_func(name) name
#endif
#ifndef __no_inline_not_in_flash_func
#define __no_inline_not_in_flash_func(name) name
#endif

// Time (must be declared before use)
extern uint64_t _mock_time_us;

// time_us_32 wraps the 64-bit mock time
static inline uint32_t time_us_32(void) { return (uint32_t)_mock_time_us; }

// Stubs for Pico SDK functions used in firmware

static inline void stdio_init_all(void) {}
static inline void sleep_ms(uint32_t ms) { (void)ms; }
static inline void sleep_us(uint64_t us) { (void)us; }
static inline void gpio_init(uint gpio) { (void)gpio; }
static inline void gpio_set_dir(uint gpio, bool out) { (void)gpio; (void)out; }
extern uint32_t _mock_gpio_pull_ups;
static inline void gpio_pull_up(uint gpio) { _mock_gpio_pull_ups |= 1u << gpio; }

// GPIO inputs: pulled up unless a test pulls the pin low
extern uint32_t _mock_gpio_low_mask;
static inline bool gpio_get(uint gpio) { return !(_mock_gpio_low_mask & (1u << gpio)); }
static inline void gpio_set_function(uint gpio, uint fn) { (void)gpio; (void)fn; }

// GPIO output state tracking (defined in mock_flash.c)
extern bool _mock_gpio_state[32];
static inline void gpio_put(uint gpio, bool value) {
    if (gpio < 32) _mock_gpio_state[gpio] = value;
}

#define GPIO_IN  false
#define GPIO_OUT true
#define GPIO_IRQ_EDGE_FALL 0x04
#define GPIO_IRQ_EDGE_RISE 0x08
#define GPIO_FUNC_PIO0 6
#define GPIO_FUNC_PIO1 7

typedef void (*gpio_irq_callback_t)(uint gpio, uint32_t events);
extern gpio_irq_callback_t _mock_gpio_irq_cb;
extern uint32_t _mock_gpio_irq_events[32];
static inline void gpio_set_irq_enabled_with_callback(uint gpio, uint32_t events,
    bool enabled, gpio_irq_callback_t cb) {
    _mock_gpio_irq_events[gpio] = enabled ? events : 0;
    _mock_gpio_irq_cb = cb;   // one callback per core, shared by all pins
}

// Time helpers
static inline uint64_t time_us_64(void) { return _mock_time_us; }
static inline void mock_set_time_us(uint64_t t) { _mock_time_us = t; }

typedef uint64_t absolute_time_t;
static inline absolute_time_t get_absolute_time(void) { return _mock_time_us; }
static inline uint32_t to_ms_since_boot(absolute_time_t t) { return (uint32_t)(t / 1000); }

// Which core the code under test believes it is on
extern uint _mock_core_num;
static inline uint get_core_num(void) { return _mock_core_num; }

// Called while firmware busy-waits; lets a test run "the other core"
extern void (*_mock_busy_wait_hook)(void);
static inline void tight_loop_contents(void) {
    if (_mock_busy_wait_hook) _mock_busy_wait_hook();
    else _mock_time_us++;
}

// Error codes
#define PICO_ERROR_TIMEOUT (-1)
// Serial input: point at a string to have it read one character at a time
extern const char *_mock_rx_input;
static inline int getchar_timeout_us(uint32_t us) {
    (void)us;
    if (_mock_rx_input && *_mock_rx_input) return *_mock_rx_input++;
    return PICO_ERROR_TIMEOUT;
}

#endif // MOCK_PICO_STDLIB_H
