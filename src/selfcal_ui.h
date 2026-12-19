// Self calibration's dialogs on the scope screen: prompts, results and the run's end, in scope_ui.c's message box
#ifndef SELFCAL_UI_H
#define SELFCAL_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "selfcal.h"

void selfcal_ui_ask(void);        // System > Self calibration: the first prompt
void selfcal_ui_results(void);    // System > Trim results
void selfcal_ui_reset_ask(void);  // System > Reset trims: the question
bool selfcal_ui_shown(void);      // one of these is in the message box: keys go to selfcal_ui_key
void selfcal_ui_key(int key, uint32_t now);
bool selfcal_ui_start(enum selfcal_step step, uint32_t now, bool from_menu);  // false (and, from the menu, says why)
void selfcal_ui_finished(uint32_t now);  // the run ended by itself
void selfcal_ui_cancelled(void);         // Back stopped the run

#endif
