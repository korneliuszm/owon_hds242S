// The sin(x)/x curve through a record's points as our gateware draws it (docs/gateware-registers.md "Traces"), for the
// firmware's own readout of a record. Hardware-free (tests/test_sinc.c).
#ifndef SINC_H
#define SINC_H

#include <stdint.h>

#define SINC_POINTS 16U  // the points a value is made of: p[SINC_BEFORE] is the one at or before its place
#define SINC_BEFORE 7
#define SINC_STEPS 64U   // the places between two points

// The value step/64 of the way from p[SINC_BEFORE] to the next, in the points' units, rounded and cut to 16 bits
int16_t sinc_value(const int16_t p[SINC_POINTS], unsigned step);

#endif
