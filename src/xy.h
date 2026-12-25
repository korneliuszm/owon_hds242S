// The maths of the X-Y view and the component tester (xy_app.c): a 1-bit picture of the two channels against each other,
// one period of a periodic signal averaged by phase, and what a part under test behaves like. Hardware-free, float only.
#ifndef XY_VIEW_H
#define XY_VIEW_H

#include <stdbool.h>
#include <stdint.h>

#define XY_W 300U              // the grid's 12 x 8 divisions of 25 px
#define XY_H 200U
#define XY_STRIDE 38U          // bytes a row
#define XY_BYTES (XY_STRIDE * XY_H)
#define XY_PHASES 256U         // bins of one period
// Lit runs a picture may have: each is up to two entries of the V12 FPGA's 8192 a frame, which the screen's other parts share
#define XY_MAX_RUNS 2200U

// Clipped to the picture's edges, as a trace off the screen
void xy_line(uint8_t *bits, int x0, int y0, int x1, int y1);
unsigned xy_runs(const uint8_t *bits);
// X the first channel, Y the second, in counts of 25 a division about the grid's centre, up and right positive. Joined by
// lines; a picture with more than XY_MAX_RUNS is drawn again as points, ever sparser. Returns the runs.
unsigned xy_draw(uint8_t *bits, const int8_t *x, const int8_t *y, unsigned n);

struct xy_fold {
    float s1[XY_PHASES], s2[XY_PHASES];
    uint16_t n[XY_PHASES];
};
// The two records averaged by phase: period = samples per period of the generator (sample rate / frequency)
void xy_fold(struct xy_fold *f, const int8_t *ch1, const int8_t *ch2, unsigned count, float period);

enum xy_part { XY_PART_NONE, XY_PART_OPEN, XY_PART_SHORT, XY_PART_R, XY_PART_C, XY_PART_L, XY_PART_RC, XY_PART_RL, XY_PART_DIODE };

struct xy_result {
    enum xy_part part;
    float r, c, l;           // ohm, farad, henry: series values of a linear part (r of RC and RL too)
    float vf_pos, vf_neg;    // XY_PART_DIODE: the voltage across it at the most current each way; 0: does not conduct that way
    float i_pos, i_neg;      // and that current, amperes
    float v_max, i_max;      // the largest |v| and |i| of the curve, for the plot's scale
};

// One point of the folded curve: the voltage across the part and the current through it. v1 = counts1 * kv1 is the
// generator's side of the series resistor, v2 the part's side; rin is the second channel's input resistance, which takes a
// little of the current. False for an empty bin.
bool xy_point(const struct xy_fold *f, unsigned bin, float kv1, float kv2, float r, float rin, float *v, float *i);
// The same point for drawing, the mean of it and XY_SMOOTH bins each side: one channel's steps become slopes, at the
// price of a knee rounded by as much (7 of 256 bins)
#define XY_SMOOTH 3U
bool xy_curve(const struct xy_fold *f, unsigned bin, float kv1, float kv2, float r, float rin, float *v, float *i);
void xy_analyze(const struct xy_fold *f, float kv1, float kv2, float r, float rin, float hz, struct xy_result *res);

#endif
