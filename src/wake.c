#include "wake.h"

#include <string.h>

bool wake_meter_moved(struct wake_meter *w, unsigned func, const char *range, bool rel, int permille, bool usable) {
    if (!usable || !range) {
        w->armed = false;
        return false;
    }
    // Autorange moving to another range means the reading moved a lot (probes from 0 V to a 9 V cell): activity, unlike
    // OpenOSC, whose new baseline missed that case. A manual range step is a key anyway.
    bool same = w->armed && w->func == func && w->rel == rel;
    if (same && strncmp(w->range, range, sizeof w->range - 1) != 0) {
        strncpy(w->range, range, sizeof w->range - 1);
        w->range[sizeof w->range - 1] = 0;
        w->ref = permille;
        return true;
    }
    if (!same) {
        w->armed = true;
        w->func = func;
        w->rel = rel;
        strncpy(w->range, range, sizeof w->range - 1);
        w->range[sizeof w->range - 1] = 0;
        w->ref = permille;
        return false;
    }
    int moved = permille > w->ref ? permille - w->ref : w->ref - permille;
    if (moved < WAKE_METER_PERMILLE) return false;
    w->ref = permille;  // a slow drift counts once each time it has gone that far
    return true;
}
