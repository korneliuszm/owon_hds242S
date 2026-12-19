// :DEBug:DFLASH:ETEST: a quick hardware soak of the data flash's erase and program on one spare sector (DF_TEST_BASE,
// just past the settings ring): erase, check blank, program 256 bytes, read back, erase, check blank. The erases are
// started and polled like the ring's, never waited out, so the main loop must keep running; the report says how often
// and the longest gap between two polls. Hardware-free over dataflash.h (tests/test_dflash_etest.c).
#ifndef DFLASH_ETEST_H
#define DFLASH_ETEST_H

#include <stdbool.h>
#include <stddef.h>

// Starts a run. False (and nothing written) when the data flash is not ready, a run is going or an erase is.
bool dflash_etest_start(void);
// Every main-loop pass: advances a running test by one small step (a started erase is only polled)
void dflash_etest_poll(void);
bool dflash_etest_running(void);
// "state=<idle|running|done|failed>,..." into BUF: the result so far. Returns the length.
size_t dflash_etest_report(char *buf, size_t cap);

#define ETEST_REPORT_MIN 192U
#define ETEST_GAP_OK_US 10000U  // a longest gap above this says the loop stalled (an erase waited out is 45 ms and up)

#endif
