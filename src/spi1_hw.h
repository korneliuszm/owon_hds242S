// SPI1 as master on PB12 (CS), PB13 (SCK), PB14 (MISO), PB15 (MOSI): the FPGA's configuration flash. The pins float, as
// stock leaves them, except while held. Polled, main loop only.
#ifndef SPI1_HW_H
#define SPI1_HW_H

#include <stdbool.h>

#include "dataflash.h"

void spi1_hw_hold(bool on);  // takes the pins, or leaves them to the FPGA
extern const struct df_bus spi1_hw_bus;

#endif
