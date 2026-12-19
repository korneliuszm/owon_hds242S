// SPI0 as master on PA4 (CS), PA5 (SCK), PA6 (MISO), PA7 (MOSI): the bus of the data flash. Polled, main loop only.
#ifndef SPI_HW_H
#define SPI_HW_H

#include <stdint.h>

#include "dataflash.h"

// SCK = PCLK2 / 4 = 30 MHz (owner, 2026-11-30): GD25Q64E AC table 8.6 allows 80 MHz for read 03h, 104 MHz for the rest.
// -DSPI_HW_PRESCALER=8U (cmake -DDATAFLASH_SCK_DIV=8) is the fallback, 15 MHz, which the SWD tools proved (spi_xfer.S).
#ifndef SPI_HW_PRESCALER
#define SPI_HW_PRESCALER 4U
#endif

void spi_hw_init(void);                   // clocks, pins, SPI0; CS high
uint32_t spi_hw_hz(void);                 // SCK as configured
extern const struct df_bus spi_hw_bus;  // for df_init

#endif
