// The scope's measurement formats and unit parsing. Pure C, no hardware: host-tested in tests/test_scpi.c.
// osc_scpi.c and zoyi_scpi.c feed it scope.c's state.
#ifndef OSCFMT_H
#define OSCFMT_H

#include <stdbool.h>
#include <stdint.h>

#include "scope.h"
#include "scpi.h"

enum oscfmt_item {
    OSCFMT_MAX, OSCFMT_MIN, OSCFMT_PKPK, OSCFMT_VAMP, OSCFMT_AVERAGE, OSCFMT_RMS,
    OSCFMT_FREQ, OSCFMT_PERIOD, OSCFMT_PWIDTH, OSCFMT_NWIDTH, OSCFMT_RTIME, OSCFMT_FTIME,
    OSCFMT_DUTY,  // percent: the screen's panel only (no stock or OpenOSC query)
};
// :MEASure:CHANnel<n>:<item>? from the FPGA's registers, scaled as stock (0803885C, emulated with set register
// answers): volts "%.4e", frequency " %.4e" Hz, times " %.4e" picoseconds, "  ?" when invalid, "OFF".
void oscfmt_measure(scpi_out_t *out, enum oscfmt_item item, const struct scope_meas *m);
// The number behind it: volts, Hz, picoseconds (period and widths); false when invalid ("  ?"). FLAG is '>' or
// '<' for a value clipped at the screen's edge, else 0. Ignores m->on.
bool oscfmt_measure_value(enum oscfmt_item item, const struct scope_meas *m, double *v, char *flag);
// A frequency or period readout that is not to be trusted at 4 digits: the counter and the screen's period disagree, or
// the counter's agreement filter found no majority. The screen shows `~`; SCPI replies stay plain numbers.
bool oscfmt_freq_unsure(const struct scope_meas *m);
// The counter's frequency, OpenOSC's quality word (CLEAN, FILTERED, UNVERIFIED, UNCERTAIN) and the agreeing reads; false
// without a count
bool oscfmt_counter(const struct scope_meas *m, double *hz, const char **quality, unsigned *group);
// The gate counter alone (whole cycles over 125 MHz ticks, any timebase); false without a count
bool oscfmt_gate_hz(const struct scope_meas *m, double *hz);

// A number with an optional SI prefix (n u µ m k) and unit, any case: "200us", "0.5", "500 mV" -> base units
bool oscfmt_parse(const char *tok, const char *unit, double *v);
long oscfmt_round(double v);

#endif
