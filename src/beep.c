#include "beep.h"

#include <stddef.h>

#include "fpga.h"

static bool enabled;
static const uint16_t *steps;  // the pattern playing, NULL none
static uint8_t count, step;
static uint32_t step_at;

static const uint16_t key_steps[] = {BEEP_KEY_MS};

void beep_set(bool on) {
    enabled = on;
    if (!on && steps) beep_stop();
}

bool beep_enabled(void) { return enabled; }

void beep_stop(void) {
    fpga_write(FPGA_BUZZER, 0);  // even with nothing playing: callers rely on it before the main loop stops
    steps = NULL;
}

void beep_play(const uint16_t *s, unsigned n, uint32_t now) {
    if (!n || n > 8U) return;
    if (!steps || (step & 1U)) fpga_write(FPGA_BUZZER, 1);  // already on: no second write (a held tone renews per frame)
    steps = s;
    count = (uint8_t)n;
    step = 0;
    step_at = now;
}

void beep_key(uint32_t now) {
    if (enabled) beep_play(key_steps, 1, now);
}

bool beep_busy(void) { return steps != NULL; }

void beep_poll(uint32_t now) {
    if (!steps || now - step_at < steps[step]) return;
    step_at += steps[step];
    if (++step >= count) {
        beep_stop();
        return;
    }
    fpga_write(FPGA_BUZZER, (step & 1U) ? 0 : 1);  // even steps sound
}
