// Stands in for board.h and log.h when scope.c is built on the host (forced with -include, after fake_fpga.h;
// the guards keep the real ones out). The calibration record is a zeroed array: scope.c uses its fallbacks.
#ifndef BOARD_H
#define BOARD_H
#define LOG_H

#include <stdint.h>

extern uint8_t rec_image[];
#define REC_BASE ((uintptr_t)rec_image)

uint32_t board_millis(void);
void board_watchdog_feed(void);
void log_printf(const char *fmt, ...);

#endif
