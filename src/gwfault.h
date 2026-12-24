// A fault of our gateware (docs/gateware-firmware.md "Fault recovery"): a lost PLL lock or a reset clears its registers
// and locks it, so its outputs go to their safe state by themselves. This notices it and sets everything up again, the
// generator's output off; after GWFAULT_TRIES in a row it gives up. Hardware-free over the ops (gwfault_hw.c).
#ifndef GWFAULT_H
#define GWFAULT_H

#include <stdbool.h>
#include <stdint.h>

#include "scope.h"

#define GWFAULT_POLL_MS 10U      // two register reads this often
#define GWFAULT_TRIES 3U         // recoveries in a row, each within GWFAULT_CALM_MS of the last
#define GWFAULT_CALM_MS 60000U
#define GWFAULT_WAIT_MS 3000U    // for the gateware to answer again, as at boot

struct gwfault_ops {
    enum scope_fpga_state (*state)(void);
    void (*down)(void);     // nothing more to the FPGA: what borrowed its settings ends
    void (*restore)(void);  // it answers: every register written again
    void (*show)(const char *text);  // given up: our gateware locked, the screen set up, TEXT on it
};

enum gwfault_phase { GWFAULT_OK, GWFAULT_DOWN, GWFAULT_FAILED };
struct gwfault_info {
    enum gwfault_phase phase;
    uint32_t recovered;  // since power-on
};

void gwfault_init(const struct gwfault_ops *ops);
void gwfault_poll(uint32_t now);  // every main-loop pass
void gwfault_info(struct gwfault_info *i);

#endif
