// scope.c's state as scope_meas.c reads it: for those two files only
#ifndef SCOPE_PRIV_H
#define SCOPE_PRIV_H

#include <stdbool.h>
#include <stdint.h>

#include "scope.h"

struct chan {
    uint8_t range;
    int16_t pos;      // counts, 25 per division
    int32_t trig_uv;  // trigger level at the BNC in microvolts, as stock keeps it (2.80 mV at 10 mV/div)
    bool on;
    uint16_t probe;   // 1, 10, 100, 1000: scales only what is shown and replied
    int32_t trig_ac_uv;  // level for AC trigger coupling, at the BNC: relative to the signal, not the position
    uint8_t input;       // enum scope_input: 0 (DC) by default
    bool bwl;
    uint8_t rec_range;   // the range the stored record was taken at (set at a stop)
};

uint8_t scope_priv_rec_range(const struct chan *c);  // rec_range while stopped, range while running

// Acquisition setup (fpga-registers.md, "Full acquisition setup"); 8K record
struct acq {
    uint32_t div, start, step, count, pre, post, len;
    int32_t shift;  // regs 0x22/0x23
    uint16_t mul, interp, comp, roll;
};

const struct chan *scope_priv_chan(int ch);
bool scope_priv_running(void);
bool scope_priv_two(void);          // both channels on
unsigned scope_priv_tb(void);       // the timebase applied
void scope_priv_acq(struct acq *a);  // the applied timebase's setup at h = 0
uint16_t scope_priv_range_mv(int r);
struct scope_info *scope_priv_info(void);
void scope_priv_wait_ms(uint32_t ms);
uint32_t scope_priv_rd32(uint8_t reg);

#endif
