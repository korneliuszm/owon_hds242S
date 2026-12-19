// The main image's fault screen (startup.c's handler calls fault_report with the stacked frame).
#ifndef FAULT_H
#define FAULT_H

#include <stdint.h>

void fault_report(const uint32_t *frame);
void fault_hex(char *out, uint32_t v);  // eight upper-case hex digits and a NUL
void fault_trigger(void);              // :DEBug:FAULT, to check the screen: never returns

#endif
