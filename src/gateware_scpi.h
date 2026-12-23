// :SYSTem:GATEware:*: the FPGA's configuration flash, the pin mapping and the FPGA's reload over USB or BLE
// (docs/scpi.md "Gateware"; host: tools/gateware.py). Hardware-free over fpgaflash.h and struct gw_hw.
#ifndef GATEWARE_SCPI_H
#define GATEWARE_SCPI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum gw_running { GW_NONE, GW_STOCK, GW_FREEHDS };  // NONE: nothing that answers as either, the mapping gateware included

struct gw_hw {
    enum gw_running (*running)(void);
    bool (*power_ok)(void);                     // enough battery, or USB
    size_t (*map)(void *dst, size_t cap);       // runs the pin mapping: bytes of its result, 0 if it can't
    const char *(*blocked)(void);               // why nothing may be installed now (gwinstall.h), NULL if it may
};

void gateware_scpi_register(const struct gw_hw *hw);
enum gw_running gateware_which(void);
// As :RELoad PRIMary: the FPGA loads its image again and the firmware starts over; false under stock's, which can't
bool gateware_ask_reload(void);
// The image to reload from, its address >> 16, once after a :RELoad; -1: none asked for
int gateware_take_reload(void);

#endif
