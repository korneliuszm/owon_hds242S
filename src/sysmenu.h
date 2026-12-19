// The System rows every screen shares (ui_system_menu): their values, the About text, and on the meter and generator
// screens the About and Restore defaults message box (the scope keeps its own box, which Self calibration also uses)
#ifndef SYSMENU_H
#define SYSMENU_H

#include <stdbool.h>
#include <stdint.h>

void sysmenu_init(const char *version);  // builds the About text
const char *sysmenu_about(void);  // About's text with the time now (one buffer, rebuilt)
// SHOWN: the text a box shows. True when it is About's and its second has passed: the text is rebuilt, redraw
bool sysmenu_about_tick(const char *shown);
extern const char sysmenu_defaults_text[];

bool sysmenu_get(uint16_t id, int32_t *v);  // false: not a shared System row
bool sysmenu_set(uint16_t id, int32_t v);
void sysmenu_set_scheme(bool contrast);  // System > Colours: High contrast or Standard, sent to the FPGA at once

// Meter and generator screens
bool sysmenu_action(uint16_t id);  // About or Restore defaults: opens the box; false for other ids
bool sysmenu_msg_shown(void);
bool sysmenu_msg_tick(void);  // the meter's and generator's box: sysmenu_about_tick of what it shows
void sysmenu_msg_close(void);  // without an answer: a mode change, whose screen may not draw it
enum { SYSMENU_KEY_FREE, SYSMENU_KEY_CLOSED, SYSMENU_KEY_RESTORED };
int sysmenu_msg_key(int key);  // with the box shown: any key closes it, F1 restores the defaults when asked
void sysmenu_msg_draw(void);   // after the screen and its menu

#endif
