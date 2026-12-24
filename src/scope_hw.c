// Which scope backend drives the FPGA: chosen once at boot from its ID registers (docs/gateware-firmware.md)
#include "scope_hw.h"

#include "fpga.h"
#include "log.h"

const struct scope_hw *scope_hw = &scope_hw_stock;

bool scope_hw_ours(uint16_t id0, uint16_t id1, uint16_t ready) {
    return id0 == SCOPE_HW_ID0_IS && id1 == SCOPE_HW_ID1_IS && ready == 1U;
}

bool scope_hw_read_ours(void) {
    uint16_t id0 = fpga_read(SCOPE_HW_ID0), id1 = fpga_read(SCOPE_HW_ID1);
    return scope_hw_ours(id0, id1, fpga_read(FPGA_READY));
}

void scope_hw_choose(void) {
    bool ours = scope_hw_read_ours();
    scope_hw = ours ? &scope_hw_fh : &scope_hw_stock;
    if (ours) log_printf("FreeHDS gateware: its own scope driver");
}
