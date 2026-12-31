// Auto Setup (the AUTO key on the scope, as OpenOSC's Quick profile): V/div for each channel that is on, a timebase
// that shows about 2.5 periods, the trigger on the larger channel at the middle of its signal. A state machine over
// scope.c's measurements (max, min, frequency), run from the screen's poll; hardware-free, host-tested.
// Bounded: AUTOSET_ROUNDS measurements and AUTOSET_TIMEOUT_MS, so at most one attenuator relay pulse (200 mV <->
// 500 mV at the BNC) per channel and round. Channel positions and coupling stay as they are.
#ifndef AUTOSET_H
#define AUTOSET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AUTOSET_ROUNDS 8          // measurements at most (a stable signal needs 2 or 3)
#define AUTOSET_TIMEOUT_MS 15000U
#define AUTOSET_PERIODS 2.5       // periods the 12 divisions should show
#define AUTOSET_FILL_DIV 6.4      // the signal's peak-peak at most this many divisions (of 8)
#define AUTOSET_EXTREME_DIV 3.8   // its top and bottom, with the channel position, at most this many from the centre (of 4)

void autoset_start(uint32_t now);
void autoset_cancel(void);                // settings back as they were before
bool autoset_active(void);
// Call about every 20 ms. True once it has finished (done, no signal) with the result in TOAST.
bool autoset_poll(uint32_t now, char *toast, size_t n);
int autoset_progress(void);               // permille for the progress bar while active

// The decisions, on their own (tests): the range index for a signal from LO_V to HI_V (volts at the probe tip) on a
// channel at POS_DIV divisions; the timebase index for a signal of HZ, keeping CUR if it is nearly as good
int autoset_pick_range(double hi_v, double lo_v, double pos_div, int probe);
unsigned autoset_pick_timebase(double hz, unsigned cur);
unsigned autoset_base_timebase(unsigned was);  // where it looks for a slow signal: WAS, the user's, but at least 1 ms/div

#endif
