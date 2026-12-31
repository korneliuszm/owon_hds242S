// A current clamp (or shunt) on the voltage inputs: DC and AC mV and V shown in amperes by a factor in mV per A. A view
// over the voltage functions, as the 4-20 mA loop is of mA DC (meterloop.h): it selects nothing. SCPI's readings are in
// amperes too, as OpenOSC's. Hardware-free (tests/test_meterclamp.c).
#ifndef METERCLAMP_H
#define METERCLAMP_H

#include <stdbool.h>
#include <stdint.h>

#include "meterfmt.h"

// The factor in hundredths of a mV per A: 0.10 to 10000.00 (10 V/A)
#define METERCLAMP_MIN 10
#define METERCLAMP_MAX 1000000
#define METERCLAMP_DEFAULT 1000  // 10 mV/A
#define METERCLAMP_PRESETS 4     // Custom, 1, 10 and 100 mV/A

static inline bool meterclamp_valid(int32_t factor) { return factor >= METERCLAMP_MIN && factor <= METERCLAMP_MAX; }
bool meterclamp_takes(enum meter_func f);  // DC V, AC V, DC mV, AC mV; no others, never a current function
double meterclamp_per_volt(int32_t factor);  // amperes per volt read
int meterclamp_preset(int32_t factor);      // its index, 0 Custom
int32_t meterclamp_preset_factor(int preset);  // 1..: its factor; anything else 0
extern const char *const meterclamp_preset_names[METERCLAMP_PRESETS + 1];

// S, a copy of the meter's session in volts, in amperes: reading, reference, statistics, unit (A, mA below 0.1 mA a digit)
// and decimals. The decimals follow the range and the factor, not the value, so the unit doesn't jump
void meterclamp_session(struct meter_session *s, int32_t factor);
void meterclamp_text(char *out, int cap, int32_t factor);  // "100mV/A", "66.7mV/A"

#endif
