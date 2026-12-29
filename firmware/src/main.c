#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include "pico/multicore.h"
#include "pico/cyw43_arch.h"
#include "config.h"
#include "encoder.h"
#include "spindle.h"
#include "stepper.h"
#include "els.h"
#include "cycle.h"
#include "protocol.h"
#include "safety.h"
#include "status.h"

// Core 1 entry: USB protocol + housekeeping (~50 Hz)
static void core1_main(void) {
    protocol_init();
    bool was_connected = false;

    while (true) {
        // Feed hold when the UI goes away. Never having had one is fine: the
        // machine can be run from the physical buttons.
        bool connected = stdio_usb_connected();
        if (was_connected && !connected) els_feed_hold();
        was_connected = connected;

        protocol_process_rx();

        const els_status_t *st = els_status_read();
        if (st) {
            status_snapshot_t snap;
            status_build(&snap, st);
            protocol_send_status(&snap);
        }

        cycle_watch();
        safety_led_update();
        sleep_ms(20); // ~50 Hz
    }
}

int main(void) {
    stdio_init_all();

    if (cyw43_arch_init()) {
        // CYW43 init failed — continue without LED
    }

    config_load();
    config_recalculate();

    encoder_init();   // X/Z glass-scale decoders (PIO0 SM1/SM2)
    spindle_init();   // Spindle decoder + DMA ring (PIO0 SM0)
    stepper_init();   // All three step generators (PIO1 SM0/1/2)
    els_init();       // FSM + engine + ramp
    safety_init();

    // The default 2 KB stack is too small for the protocol's text buffers
    static uint32_t core1_stack[8192 / sizeof(uint32_t)];
    multicore_launch_core1_with_stack(core1_main, core1_stack, sizeof(core1_stack));

    // Core 0: hard real-time loop (free-running, no sleep)
    while (true) {
        safety_watchdog_feed();
        safety_debounce_update();

        // ELS FSM + spindle update (spindle_update called inside els_fsm_step)
        els_update();

        // E-stop interlock: FSM handles it internally; still gate engage button
        // Physical button edge-detect → inject FSM events
        {
            static bool prev_engage = false;
            bool engage_now = button_engage_pressed();
            if (engage_now && !prev_engage) els_button_engage();
            prev_engage = engage_now;
        }
        {
            static bool prev_fh = false;
            bool fh_now = button_feed_hold_pressed();
            if (fh_now && !prev_fh) els_button_feed_hold();
            prev_fh = fh_now;
        }

        {
            static bool prev_start = false;
            bool start_now = button_cycle_start_pressed();
            if (start_now && !prev_start) els_button_cycle_start();
            prev_start = start_now;
        }

        // Update glass-scale DRO (X/Z encoders)
        encoder_update();
    }
}
