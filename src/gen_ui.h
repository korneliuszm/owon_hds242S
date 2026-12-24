// Generator screen: fills the UI toolkit's generator view (src/ui/gen_screen.c) from gen.c, edits its settings
// from the keys, and redraws only on change. The output is left as it is on entering and leaving.
#ifndef GEN_UI_H
#define GEN_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "gen.h"

void gen_ui_enter(void);  // palette, frame and a full redraw
void gen_ui_redraw(void);  // a full redraw on the next pass, as the other screens' (keeps an edit in progress)
void gen_ui_key(int key, uint32_t now);
void gen_ui_repeat(int key, uint32_t now);  // a held arrow repeating: Up/Down and the number editor only
bool gen_ui_poll(uint32_t now);  // every main-loop pass on this screen; true when it sent a frame
void gen_ui_toast(const char *text, uint32_t now);
bool gen_ui_toast_free(uint32_t now);  // no toast up but the FPGA install's own
uint32_t gen_ui_state(void);  // as scope_ui_state: the System menu's depth, editing, row id
// The one place the generator's settings are read and set from the UI (this screen and the scope's Generator menu):
// rows are UI_GEN_ROW_* (src/ui/gen_screen.h), values in the screen's units (Hz, mV, %), clamped to the shape's limits
int32_t gen_ui_value(uint8_t row);
void gen_ui_apply(uint8_t row, int32_t v);  // the times (HIGH, LOW): thousandths of the editor's unit
void gen_ui_shape(enum gen_shape s);  // the output stays as it was

#endif
