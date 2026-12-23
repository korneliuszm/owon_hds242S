// The beeper: reg AB = 1 sounds it at its one pitch, 0 stops it (stock's 50 ms per key; measured 2026-12-01). Every sound
// goes through here, one at a time, so none switches off another's: the key beep (off by default), auto hold's beep,
// the meter's diode beep (meter.c) and its limit alarm (meter_ui.c).
#ifndef BEEP_H
#define BEEP_H

#include <stdbool.h>
#include <stdint.h>

#define BEEP_KEY_MS 50U

void beep_set(bool on);  // the System > Key beep setting; off stops a sound in progress
bool beep_enabled(void);
// Silences the buzzer (writes it off, playing or not): before anything that holds the main loop or leaves it
// (beep_poll ends a sound only there): a long key action, the loader slot write, the jump into the loader
void beep_stop(void);
void beep_key(uint32_t now);   // a physical key went down: a beep if enabled
// Plays STEPS (ms on, off, on, ...; N at most 8), replacing any sound; STEPS must outlive it (a static table)
void beep_play(const uint16_t *steps, unsigned n, uint32_t now);
bool beep_busy(void);  // a sound is playing: one that can wait (the meter's limit alarm) doesn't cut it short
void beep_poll(uint32_t now);  // every main-loop pass: moves the pattern on and ends it

#endif
