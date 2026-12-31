// Image 2's meter screen (UI toolkit, src/ui/meter_screen.c), keys and once-a-second log line, on meter.c.
#ifndef METER_UI_H
#define METER_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "meterfmt.h"

struct meter_trend;
void meter_ui_init(void);           // after lcd_init: the toolkit's palette and frame (else the first poll does it)
// Entering the meter screen: a full redraw, no trend until meter_ui_lend() gives it its place, where it starts anew
// (NULL takes the place back: nothing writes there any more)
void meter_ui_enter(uint32_t now);
void meter_ui_lend(struct meter_trend *storage);
bool meter_ui_poll(uint32_t now);   // call often: trend points, redraws only on change at most 20 Hz; true: sent
void meter_ui_key(int key, uint32_t now);
void meter_ui_repeat(int key);  // a held key's repeats: the Settings menu only
void meter_ui_hold(int key, uint32_t now);  // a key held 1 s: Trig toggles relative
void meter_ui_log(void);
void meter_ui_redraw(void);          // full redraw on the next poll (after an overlay)
void meter_ui_toast(const char *text, uint32_t now);
bool meter_ui_toast_free(uint32_t now);  // no toast up but the FPGA install's own
// The trend's time span (meterfmt.h METER_SPAN_*): Left/Right in the trend view; kept with the settings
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
bool meter_ui_trend_shown(void);  // Settings > Meter > Trend graph (HOR)
void meter_ui_show_trend(bool on);
bool meter_ui_debug(void);        // the debug line (frame counters and the raw frame, for bring-up)
void meter_ui_set_debug(bool on);
uint32_t meter_ui_state(void);    // as scope_ui_state: the Settings menu's depth, editing, row id
// The 4-20 mA loop (meterloop.h): a view of mA DC, on while mA DC is the target; it never selects current itself
bool meter_ui_loop(void);
void meter_ui_set_loop(bool on);  // on only takes while mA DC is the target (CONF:LOOP selects it first)
struct meterloop;
const struct meterloop *meter_ui_loop_settings(void);
void meter_ui_set_loop_settings(const struct meterloop *c);  // an invalid one gives the defaults
// The battery test (battest.h): a view of DC V, on while DC V is the target
bool meter_ui_battery(void);
bool meter_ui_set_battery(bool on);  // on starts it afresh; false off the meter screen or outside DC V (CONF:BATT selects it first)
// A current clamp on the voltage inputs (meterclamp.h): V and mV shown in amperes. Off at power-on, the factor kept
void meter_ui_set_clamp(bool on);
int32_t meter_ui_clamp_factor(void);
void meter_ui_set_clamp_factor(int32_t factor);  // an invalid one gives the default
int32_t meter_ui_clamp_in(enum meter_func f);    // the factor F's readings are shown by, 0: as they are
int32_t meter_ui_session(struct meter_session *s);  // the session as shown, in amperes with a clamp; its factor, 0 none
// The limit alarm (meteralarm.h) on the value in the big digits
struct meteralarm;
const struct meteralarm *meter_ui_alarm_settings(void);
bool meter_ui_alarm_watching(void);  // on the meter screen, not paused: Auto off waits (main.c)
void meter_ui_set_alarm_settings(const struct meteralarm *c);  // an invalid one gives the defaults: off
// A Settings > Meter row's value and change by its menu id (menu_scope.h), as the menu makes it: SYST:DMM:CONT's rows
int32_t meter_ui_setting(uint16_t id);
void meter_ui_set_setting(uint16_t id, int32_t v);

#endif
