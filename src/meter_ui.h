// Image 2's meter screen (UI toolkit, src/ui/meter_screen.c), keys and once-a-second log line, on meter.c.
#ifndef METER_UI_H
#define METER_UI_H

#include <stdbool.h>
#include <stdint.h>

struct meter_trend;
void meter_ui_init(void);           // after lcd_init: the toolkit's palette and frame (else the first poll does it)
// Entering the meter screen: the trend in STORAGE (held until the next enter), restarted; a full redraw
void meter_ui_enter(struct meter_trend *storage, uint32_t now);
bool meter_ui_poll(uint32_t now);   // call often: trend points, redraws only on change at most 20 Hz; true: sent
void meter_ui_key(int key, uint32_t now);
void meter_ui_repeat(int key);  // a held key's repeats: the Settings menu only
void meter_ui_hold(int key, uint32_t now);  // a key held 1 s: Trig toggles relative
void meter_ui_log(void);
void meter_ui_redraw(void);          // full redraw on the next poll (after an overlay)
void meter_ui_toast(const char *text, uint32_t now);
// The trend's time span (meterfmt.h METER_SPAN_*): Up/Down on the meter screen; kept with the settings
// The voltage warning's settings (meterfmt.h METER_HV_*): on, thresholds in volts (10-250), the reading's colour index
void meter_ui_tick(uint32_t now);  // every loop pass on the meter screen: the voltage warning and the last reading's time
void meter_ui_led(bool *hold, bool *warn, uint32_t *reading_ms);  // the key light's inputs (led.h), as of the last tick
bool meter_ui_hv_on(void);
unsigned meter_ui_hv_volts(bool ac);
unsigned meter_ui_hv_colour(void);
void meter_ui_set_hv_on(bool on);
bool meter_ui_set_hv_volts(bool ac, unsigned v);  // false outside METER_HV_MIN..MAX
bool meter_ui_set_hv_colour(unsigned c);           // false past METER_HV_COLOURS
unsigned meter_ui_dbm_ref(void);                   // the dBm readout's reference: 0 off, 1 50 ohm, 2 600 ohm
bool meter_ui_set_dbm_ref(unsigned r);             // false past METER_DBM_REFS
uint8_t meter_ui_trend_span(void);
void meter_ui_set_trend_span(uint8_t span);
bool meter_ui_trend_shown(void);  // Settings > Meter > Trend graph (Down shows it, Up hides it)
void meter_ui_show_trend(bool on);
bool meter_ui_debug(void);        // the debug line (frame counters and the raw frame, for bring-up)
void meter_ui_set_debug(bool on);
uint32_t meter_ui_state(void);    // as scope_ui_state: the Settings menu's depth, editing, row id

#endif
