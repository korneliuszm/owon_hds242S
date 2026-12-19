// Which of several reads of the FPGA's period counter (periods D4, span DE) to believe. The pair is read at two
// moments and at 5-500 ns/div a read is now and then far off (30 MHz at 500 ns/div read 5.2 MHz in 12 of 30 reads,
// 2026-11-30), while the good ones agree. Hardware-free, host-tested.
#ifndef CTRFILTER_H
#define CTRFILTER_H

#include <stdint.h>

#define CTR_HIST 5
#define CTR_AGREE_PCT 3  // two reads agree when their periods per sample differ by at most this

// Index of the read in the largest group of agreeing reads (reads with no period or span agree with each other);
// the newest of equals. n is 1 to CTR_HIST. GROUP (may be NULL) gets that group's size: 2 of 5 or fewer is no majority.
unsigned ctr_pick(const int16_t *periods, const int16_t *span, unsigned n, unsigned *group);

#endif
