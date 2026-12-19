#include "led.h"

static bool base(const struct led_in *in, uint32_t now) {
    switch (in->screen) {
    case LED_SCOPE:
        if (!in->running) return false;                                           // stopped: red
        if (in->waiting && in->single) return now % LED_SINGLE_MS < LED_SINGLE_MS / 2;  // armed: slow blink
        if (in->waiting) return in->trig_ms && now - in->trig_ms < LED_TRIG_MS;  // Normal: a flash per trigger
        return true;                                                              // acquiring: green
    case LED_METER:
        if (in->warn) return now / LED_WARN_MS % 2U == 0;  // high voltage: fast alternation
        if (in->hold) {                                     // held: a double blip, so it is not taken for live
            uint32_t p = now % LED_HOLD_MS;
            return p < LED_BLIP_MS || (p >= 3 * LED_BLIP_MS && p < 4 * LED_BLIP_MS);
        }
        return in->reading_ms && now - in->reading_ms < LED_LIVE_MS;  // live: steady green; red if U15 stops
    case LED_GEN: return in->gen_on;
    }
    return false;
}

bool led_green(const struct led_in *in, uint32_t now) {
    bool g = base(in, now);
    uint32_t p = now % LED_BATT_MS;
    if (in->battery_low && p < 500U && p / 100U % 2U == 0) g = !g;  // inverted at 0, 200 and 400 ms
    return g;
}
