// FPGA register indexes from the stock firmware (docs/re/bringup-notes.md, sections 5-6); fpga.h accesses them,
// and the host tests' fake_fpga.h shares them.
#ifndef FPGA_REGS_H
#define FPGA_REGS_H

enum {
    FPGA_LCD_DATA = 0x01,   // frame half-words are streamed here
    FPGA_LCD_WRITE = 0x02,  // 1 while a frame is streamed
    FPGA_RUN = 0x03,        // layers: 1 MCU frame only, 3 frame plus traces (likely; fpga-registers.md)
    FPGA_READY = 0x49,      // reads 1 once the FPGA is configured
    FPGA_METER = 0xAA,      // bit 0: meter chip on (likely); bit 1: set by some input patterns (meter.c)
    FPGA_BUZZER = 0xAB,
    FPGA_BACKLIGHT = 0xAD,  // duty, at most 1000
    FPGA_PALETTE = 0xC0,    // 0xC0 + n: RGB565 colour of pixel value n + 3 (0xCD: FPGA layer only)
#ifdef BOARD_HDS242S_V12
    FPGA_PANEL = 0xFD,      // the V12 FPGA image moved the panel bridge (index table entry 0xC6)
#else
    FPGA_PANEL = 0xFC,      // serial bridge to the LCD panel's driver (likely): (register << 8) | value
#endif
};

#endif
