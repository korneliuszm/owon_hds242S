// System > FPGA image on the scope screen: the choice, the question, the result (gwinstall.h), in scope_ui.c's message box;
// the progress box while an install runs is scope_ui.c's
#ifndef GATEWARE_UI_H
#define GATEWARE_UI_H

#include <stdbool.h>
#include <stdint.h>

void gateware_ui_ask(void);
void gateware_ui_tell(const char *text);  // the automatic install's last word (a constant): shown once no box or menu is open
bool gateware_ui_writing(void);  // an install the user started runs: its progress box, and the keys do nothing
bool gateware_ui_shown(void);  // one of these is in the message box: keys go to gateware_ui_key
void gateware_ui_key(int key, uint32_t now);
void gateware_ui_poll(void);   // each pass of the scope screen: an install that ended shows its result

#endif
