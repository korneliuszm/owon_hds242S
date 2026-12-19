// Power-key feedback: while the key is held, a box with a progress bar; on release the screen comes back.
#ifndef POWER_UI_H
#define POWER_UI_H

#include <stdbool.h>
#include <stdint.h>

// Call every main-loop pass with the key state; returns true when the hold is complete (power off now).
bool power_ui_poll(bool held, uint32_t now, uint32_t hold_ms);
void power_ui_final(const char *title);  // "Powering off", "Battery low": the last frame, before the rail drops
bool power_ui_shown(void);  // the box is up: screens must not redraw under it (they flickered, 2026-11-29)

#endif
