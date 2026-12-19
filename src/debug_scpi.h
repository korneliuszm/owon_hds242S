// Debug commands over USB, so day-to-day testing needs no probe: key presses, the status block, the log,
// a screenshot and guarded FPGA register access (docs/scpi.md "Debug commands").
#ifndef DEBUG_SCPI_H
#define DEBUG_SCPI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scrpng.h"

// status: main.c's status block (sent as is); inject_key: its field that main presses once and clears.
void debug_scpi_register(const volatile void *status, size_t len, volatile uint32_t *inject_key);
bool debug_screen_busy(void);  // a screenshot is being read back: send no LCD frame meanwhile
extern const struct scrpng_hw debug_screen_hw;  // the FPGA read-back as scrpng.c wants it (the Save key, DISP:DATA?)

#endif
