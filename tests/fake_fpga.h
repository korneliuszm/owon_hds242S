// Stands in for src/fpga.h in host tests (forced with -include; its guard keeps the real one out):
// register access goes to functions the test defines.
#ifndef FPGA_H
#define FPGA_H

#include <stdbool.h>
#include <stdint.h>

#include "fpga_regs.h"

void fpga_write(uint8_t index, uint16_t value);
uint16_t fpga_read(uint8_t index);
volatile uint16_t *fpga_reg(uint8_t index);  // only gen.c needs it (the table port); test_selfcal_hw defines it

#endif
