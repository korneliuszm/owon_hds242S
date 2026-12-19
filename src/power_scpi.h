// SYST:POW:TIM, SYST:DISP:TIM and SYST:DISP:DIM (OpenOSC's names) on powermgr.c's settings
#ifndef POWER_SCPI_H
#define POWER_SCPI_H

#include <stdint.h>

void power_scpi_register(void);
// The menu rows behind SYST:SET's scope paths (menu_scpi.c: scope_ui_setting and scope_ui_set_setting)
void power_scpi_rows(int32_t (*get)(uint16_t id), void (*set)(uint16_t id, int32_t v));

#endif
