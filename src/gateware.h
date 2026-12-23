// The FPGA's gateware on the scope: which one runs, its flash (fpgaflash.c), the pin mapping (pinmap.c) and the reload.
#ifndef GATEWARE_H
#define GATEWARE_H

#include <stdbool.h>

void gateware_init(bool power_on);  // POWER_ON: the scope was switched on, so the FPGA loaded its image; after scpi_init: :SYSTem:GATEware:*
void gateware_poll(void);        // every main-loop pass: a running flash job goes on, the automatic install
bool gateware_busy(void);        // a flash job runs: no auto-off
bool gateware_reload_due(void);  // :RELoad was asked for: gateware_reload, then the firmware starts over
void gateware_reload(void);      // nothing when none is due

#endif
