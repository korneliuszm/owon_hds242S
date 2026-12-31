// Calibration-derived FPGA values from the unit's TXT record, as stock V8.8.0 computes them (docs/re/fpga-registers.md,
// "Calibration formulas"; tools/re/calformulas.py). Pure C: host-tested.
#ifndef CAL_H
#define CAL_H

#include <stdbool.h>
#include <stdint.h>

#include "boardmap.h"

// The record in MCU flash (0x674 bytes): read only, never written (AGENTS.md). Host checks override REC_BASE.
#ifndef REC_BASE
#define REC_BASE ((uintptr_t)boardmap()->rec)
#endif
#define CAL_REC ((const uint8_t *)(REC_BASE))
#define CAL_REC_LEN 0x674U

// cal_check() bits: which parts of the record look wrong (each part falls back to stock's values on this unit)
enum {
    CAL_BAD_ID = 1U << 0,      // no "HDS2" model string: every part is suspect
    CAL_BAD_FRONT = 1U << 1,   // trims, position DACs, interleave offset, D0
    CAL_BAD_GEN = 1U << 2,     // generator ranges, amplitude and offset points, flatness
    CAL_BAD_TDELAY = 1U << 3,  // trigger-delay table rows 0-2, or a model whose branches aren't modelled
};
int16_t cal_half_trim(const uint8_t *r);  // reg 5A less 59 with one channel on; 0 where the unit has none
unsigned cal_check(const uint8_t *rec);

struct cal_gen {
    uint16_t r54, r5b, r56;
    int range;           // amplitude range used (index into record +0x46C)
    long amp_mv, off_mv;  // open-circuit values after the load conversion
};
// amp_mv: Vpp at the load; load_ohm 0 = High-Z; on false gives 56 the 0 V code (stock's output-off value)
long cal_gen_floor_mv(const uint8_t *rec);  // the amplitude table's first point: stock holds it below (20 mVpp here)
void cal_gen(const uint8_t *rec, long amp_mv, long off_mv, double freq_hz, unsigned load_ohm, bool on,
             struct cal_gen *g);

struct cal_tdelay {
    int16_t shift;  // regs 22/23 (sign-extended to 32 bits)
    uint16_t r24;
    uint8_t row, idx;
};
// rate in MS/s, zip = samples per column (1E), interp (25), hoff in display columns; false: not computable
bool cal_tdelay(const uint8_t *rec, double rate_msps, uint32_t zip, uint32_t interp, bool depth8k, int hoff,
                struct cal_tdelay *t);

// Trigger thresholds 33/34 (35/36) in counts: level in uV (stock's unit), V/div in mV, position in counts (25 per division)
void cal_trig(long long level_uv, long vdiv_mv, int pos, bool falling, int16_t *upper, int16_t *lower);
int cal_trig_counts(long long level_uv, long vdiv_mv);  // trunc(level / (V/div) x 25), before position and clamp

// Stock's loop writes these every pass (08045528). Period comparator (D6/D7, D8/D9): midpoint of max and min
// +-4 counts; left at the FPGA's reset values, noise on a slow edge counts as extra periods.
void cal_period_levels(int16_t max, int16_t min, int16_t *upper, int16_t *lower);
// F2/F3 from E8/F1: two signed bytes (low: upper level, high: lower, likely) moved 10 % of their gap inward
uint16_t cal_edge_levels(uint16_t e8);

#endif
