#ifndef MOCK_HARDWARE_WATCHDOG_H
#define MOCK_HARDWARE_WATCHDOG_H

#include <stdint.h>
#include <stdbool.h>

extern int _mock_watchdog_fed;

typedef struct { volatile uint32_t load; } watchdog_hw_t;
extern watchdog_hw_t _mock_watchdog_hw;
#define watchdog_hw (&_mock_watchdog_hw)

static inline void watchdog_enable(uint32_t timeout_ms, bool pause_on_debug) {
    (void)timeout_ms; (void)pause_on_debug;
}
static inline void watchdog_update(void) {
    _mock_watchdog_fed++;
}

#endif
