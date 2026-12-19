// FPGA register access on EXMC bank 0 region 0: 256 16-bit registers, index i at 0x60000000 + (i << 17).
#ifndef FPGA_H
#define FPGA_H

#include <stdbool.h>
#include <stdint.h>

#include "fpga_regs.h"

void fpga_bus_init(void);
bool fpga_wait_ready(uint32_t timeout_ms);

static inline volatile uint16_t *fpga_reg(uint8_t index) {
    return (volatile uint16_t *)(0x60000000UL + ((uint32_t)index << 17));
}
static inline void fpga_write(uint8_t index, uint16_t value) { *fpga_reg(index) = value; }
static inline uint16_t fpga_read(uint8_t index) { return *fpga_reg(index); }

#endif
