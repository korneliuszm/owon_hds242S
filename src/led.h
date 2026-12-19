// The Play/Pause key's light: red, green while PB9 is low (board.c). Its pattern per screen (owner, 2026-12-04),
// decided here from states and times (hardware-free: tests/test_led.c); modes.c drives PB9 with it every loop pass.
// The loader alternates every 250 ms and stage 0 faster: no pattern here repeats those (docs/user-guide.md "Key light").
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum led_screen { LED_SCOPE, LED_METER, LED_GEN };

struct led_in {
    enum led_screen screen;
    bool running;         // scope: acquiring
    bool waiting;         // scope: no trigger yet in Normal or Single (WAIT)
    bool single;          // scope: the sweep is Single
    uint32_t trig_ms;     // scope: when a trigger was last seen (0: never)
    uint32_t reading_ms;  // meter: when the last new reading arrived (0: none)
    bool hold;            // meter: the reading is held (Hold or auto hold)
    bool warn;            // meter: the voltage warning is up
    bool gen_on;          // generator: the output is on
    bool battery_low;
};

#define LED_WARN_MS 60U      // voltage warning: green and red alternate this often (8 Hz)
#define LED_BLIP_MS 50U      // meter held: each blip of the double blip
#define LED_LIVE_MS 2000U    // meter: green while a reading came within this (no flicker per reading; owner)
#define LED_HOLD_MS 2000U    // meter held: a double blip this often
#define LED_SINGLE_MS 1000U  // scope, Single armed: a slow blink, half green
#define LED_TRIG_MS 80U      // scope waiting in Normal: green this long after each trigger
#define LED_BATT_MS 10000U   // low battery: three short inversions this often, over any pattern

bool led_green(const struct led_in *in, uint32_t now);
