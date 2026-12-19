// The generator's library shapes (stock's list, our own maths): one value per point of the period, scaled so each
// shape's lowest point is 0 and its highest 1. Hardware-free, float only: gen.c fills the table, the screen draws it.
#ifndef GENWAVE_H
#define GENWAVE_H

enum genwave {
    GENWAVE_STAIR_UP, GENWAVE_STAIR_DN, GENWAVE_STAIR_UD, GENWAVE_EXP_RISE, GENWAVE_EXP_FALL, GENWAVE_LOG,
    GENWAVE_SINC, GENWAVE_GAUSS, GENWAVE_LORENTZ, GENWAVE_HSINE, GENWAVE_AMP_ALT, GENWAVE_ATT_ALT, GENWAVE_BESSEL_J,
    GENWAVE_BESSEL_Y, GENWAVE_COUNT
};

extern const char *const genwave_names[];  // as the screen shows them, GENWAVE_COUNT of them, then 0
// The Wave rows' choices: genwave_names, then GENWAVE_USER (the host's table, genuser.h), then 0
#define GENWAVE_USER GENWAVE_COUNT
extern const char *const genwave_choices[];

// Shape w at p (0 <= p < 1 of the period), 0..1; an unknown w gives 0.5
float genwave_value(int w, float p);

// The maths under it, exposed for the host test: sin(2 pi t), e^x (x <= 88), ln x (x > 0), J0 and Y0 (Y0: x > 0)
float genwave_sin_turns(float t);
float genwave_exp(float x);
float genwave_ln(float x);
float genwave_j0(float x);
float genwave_y0(float x);
float genwave_raw(int w, float p);  // before scaling: genwave_range[w] holds its lowest and highest
extern const float genwave_range[GENWAVE_COUNT][2];

#endif
