// Image 3's screen and keys: fills the UI toolkit's scope view from scope.c and gen.c, runs the settings menus
// on them, and redraws the frame only when what it shows has changed (keys, menus, SCPI, the FPGA's state).
#ifndef SCOPE_UI_H
#define SCOPE_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "selfcal.h"
#include "ui/widgets.h"

#define SCOPE_UI_MEAS_ITEMS 12  // measurement panel items (bits of the panel's selection; new ones appended)

void scope_ui_init(const char *version);  // after lcd_init and scope_init: palette, frame, first draw
void scope_ui_key(int key, uint32_t now);
void scope_ui_hold(int key, uint32_t now);  // F1-F4 or Play held 1 s (main.c); the tap already acted
void scope_ui_repeat(int key, unsigned n, uint32_t now);  // a held arrow: the nth repeat
bool scope_ui_poll(uint32_t now);  // every main-loop pass; true when it sent a frame
uint32_t scope_ui_flush_us(void);  // the last frame's time, painting and sending (frame_us)
void scope_ui_redraw(void);          // full redraw on the next poll (after an overlay)
uint32_t scope_ui_state(void);     // menu depth | editing << 7 | selected item id << 16; 0 when closed
void scope_ui_toast(const char *text, uint32_t now);
bool scope_ui_toast_free(uint32_t now);  // no toast up but the FPGA install's own
// :SYSTem:TRIM:RUN: starts a Self calibration step unless a prompt, Auto Setup or another run is up; false if not
bool scope_ui_trim_start(enum selfcal_step step, uint32_t now);
// The message box and toast, for selfcal_ui.c: a box with its own keys (no Restore-defaults confirm), closed by the caller
void scope_ui_msg(const char *title, const char *text, const ui_key_t *keys);
void scope_ui_msg_close(void);
void scope_ui_toast_clear(void);
// The screen's own settings (settings.c): measurement panel items (bit = row), its channel, panel shown
void scope_ui_prefs(uint16_t *meas_on, uint8_t *meas_ch, bool *readouts);
void scope_ui_set_prefs(uint16_t meas_on, uint8_t meas_ch, bool readouts);
int32_t scope_ui_setting(uint16_t id);  // a menu row's value (ui/menu_scope.h ids), as the menu shows it
void scope_ui_set_setting(uint16_t id, int32_t v);  // as the menu sets it; menu_scpi.c checks the range
bool scope_ui_setting_enabled(uint16_t id);  // the row takes a change now (the menu greys it otherwise)
void scope_ui_run_row(uint16_t id);          // an action row, as its key
bool scope_ui_busy(void);  // Auto Setup or Self calibration runs: remote menu writes are refused
// OpenOSC's Analyze actions (ANAL:ACT): positions to 0, pan to 0, trigger at 50 %, a Single capture; false: refused now
enum scope_ui_action { SCOPE_UI_CENTER, SCOPE_UI_RESET_PAN, SCOPE_UI_LEVEL50, SCOPE_UI_SINGLE };
bool scope_ui_analyze(enum scope_ui_action a);
bool scope_ui_grid(void);           // Display > Grid: the frame and grid dots shown
bool scope_ui_meas_both(void);      // Measure > Source Both: CH1 and CH2 panels (with CH2 on), first 4 items
void scope_ui_set_meas_both(bool on);
bool scope_ui_span_record(void);    // Measure > Span: Record (the stopped record), else Screen
void scope_ui_set_span_record(bool on);
void scope_ui_set_grid(bool on);
// Trigger > Save on Single: a screenshot once a Single capture has finished by itself and is on the screen
bool scope_ui_dec_table(void);  // Decode > View: Table (the arrows scroll it) or Strip
void scope_ui_set_dec_table(bool on);
bool scope_ui_single_save(void);
void scope_ui_set_single_save(bool on);
bool scope_ui_single_save_due(uint32_t now, uint32_t *since);  // a save is waiting (since: when it became due)
void scope_ui_single_save_clear(void);                          // started, or given up
uint16_t scope_ui_palette_cd(void);  // the RGB565 in palette entry CD now (screenshots colour the grid with it)

#endif
