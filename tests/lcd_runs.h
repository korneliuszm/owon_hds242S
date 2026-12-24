// Colour runs of a whole frame (gfx's 4 bits a pixel, row by row). Stock's FPGA keeps our layer as runs, 8,192 a frame,
// and shows the top of the frame again where they end (docs/internals.md "Run limit").
#ifndef LCD_RUNS_H
#define LCD_RUNS_H

#include <stdint.h>

#include "ui/gfx.h"

#define LCD_RUNS_MAX 8192

// Each row begins a run here, though the scope's picture fits runs that go on over a row's end: at most 239 too many.
// *END the first pixel past the limit, -1 if all fit.
static inline int lcd_runs(const uint8_t *frame, int *end) {
    int runs = 0, prev = -1;
    *end = -1;
    for (int i = 0; i < GFX_W * GFX_H; i++) {
        int v = i & 1 ? frame[i / 2] & 0x0F : frame[i / 2] >> 4;
        if (v != prev || i % GFX_W == 0) {
            if (runs == LCD_RUNS_MAX) *end = i;
            runs++;
        }
        prev = v;
    }
    return runs;
}

#endif
