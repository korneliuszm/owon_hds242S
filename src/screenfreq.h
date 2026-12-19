// Period of the signal on the screen, in columns, from the screen readout: rising crossings of the middle level
// with hysteresis, interpolated linearly. Hardware-free; scope.c feeds it the readout column by column.
#ifndef SCREENFREQ_H
#define SCREENFREQ_H

#include <stdbool.h>

#define SF_MIN_SWING 8    // counts (0.32 div): less is noise
#define SF_MIN_COLS 4.5f  // a period shorter has too few columns for a clean crossing (one value per column)
// (max, min) pairs: a sine under about 4 columns aliases (40 MHz at 200 ns/div, 3.1 columns, reads 4-5), so a wide margin
#define SF_MIN_COLS_PAIRS 8.0f
#define SF_MAX_COLS 150.0f  // longer than this the screen holds under two periods

struct sf {
    int mid, hyst, prev, i, n;
    bool armed, ok;
    float first, last;
};

// MAX and MIN are the channel's extremes in the readout's counts; ok is false when the swing is too small
void sf_init(struct sf *s, int max, int min);
void sf_push(struct sf *s, int v);  // the next column, left to right
// Mean period in columns over the crossings seen; false with fewer than two crossings or a period out of range
// (under MIN_COLS, or over SF_MAX_COLS)
bool sf_period(const struct sf *s, float min_cols, float *cols);

#endif
