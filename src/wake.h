// Wake on measurement (OpenOSC #169, its Settings > Power): the instrument on show restarts the dim and auto-off timers
// as a key does, the meter when its reading moves, the scope on a triggered capture. Hardware-free (tests/test_wake.c).
#ifndef WAKE_H
#define WAKE_H

#include <stdbool.h>

enum wake_on { WAKE_OFF, WAKE_METER, WAKE_SCOPE, WAKE_BOTH, WAKE_CHOICES };

#define WAKE_METER_PERMILLE 100  // a tenth of the range's full scale, as OpenOSC's ActivityDetector

struct wake_meter {
    bool armed;  // a baseline is held
    unsigned func;
    bool rel;
    char range[8];
    int ref;  // thousandths of full scale, signed
};

// One reading: true when it is activity (a tenth of full scale, or another range). usable false (hold, mV, no reading)
// drops the baseline; another function or relative state starts a new one. Callers map OL to 1100: modes.c.
bool wake_meter_moved(struct wake_meter *w, unsigned func, const char *range, bool rel, int permille, bool usable);

#endif
