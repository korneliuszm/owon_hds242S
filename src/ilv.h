// This unit's own trims on top of stock's, kept in the settings record, per range (docs/internals.md):
// - interleave: the two ADC halves of the 250 MS/s mode (one channel on) differ a little in gain, offset and timing.
//   Stock corrects them once per unit with registers 5A (gain trim of half B), B3 (its offset) and D0 (clock phase); the
//   steps here are per CH1 range, set with :DEBug:ILV or found by Self calibration (selfcal.c).
// - zero: DAC units added to the position DAC (regs 50/51) of each channel, so a 0 V input reads 0 (Self calibration).
// Hardware-free. All zero = stock's registers.
#ifndef ILV_H
#define ILV_H

#include <stdbool.h>
#include <stdint.h>

#define ILV_RANGES 10  // CH1 ranges 10 mV ... 10 V/div (index = scope.c's range)

struct ilv_trim {
    int8_t db3;           // counts added to reg B3 (half B's offset): whole counts only
    int8_t d5a;           // added to reg 5A (half B's gain trim): about 0.14 % of gain a step
    int16_t zero[2];      // CH1, CH2: position DAC units added at this range (positive: the trace moves down)
};

struct ilv_cal {
    struct ilv_trim r[ILV_RANGES];
    int8_t d0;            // added to the record's ADC clock phase (reg D0)
    uint8_t unit[3];      // tag of the unit the trims were made on (scope.c: from its calibration record), 0: untagged
};
_Static_assert(sizeof(struct ilv_cal) == 64, "struct ilv_cal is part of the settings record");

#define ILV_DB3_MAX 16
#define ILV_D5A_MAX 24
#define ILV_D0_MAX 8  // steps of stock's own +-64 setting
#define ILV_ZERO_MAX 1500  // DAC units: 16 counts at the 10 V range (37.6 units a count)

bool ilv_valid(const struct ilv_cal *c);
bool ilv_is_zero(const struct ilv_cal *c);  // every trim zero; the unit tag is not a trim

#endif
