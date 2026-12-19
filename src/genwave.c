// The generator's library shapes: stock offers them (strings in its image); the formulas, ranges and maths are ours.
#include "genwave.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

const char *const genwave_names[] = {"StairUp", "StairDn", "StairUD", "ExpRise", "ExpFall", "Log", "Sinc", "Gauss",
                                     "Lorentz", "HSine", "AmpALT", "AttALT", "BesselJ", "BesselY", 0};
_Static_assert(sizeof genwave_names / sizeof genwave_names[0] == GENWAVE_COUNT + 1, "a name per shape");
const char *const genwave_choices[] = {"StairUp", "StairDn", "StairUD", "ExpRise", "ExpFall", "Log", "Sinc", "Gauss",
                                       "Lorentz", "HSine", "AmpALT", "AttALT", "BesselJ", "BesselY", "User", 0};
_Static_assert(sizeof genwave_choices / sizeof genwave_choices[0] == GENWAVE_USER + 2, "the names, then User");

#define PI 3.14159265f
#define LN2 0.693147181f

float genwave_sin_turns(float t) {  // reduced to a quarter turn, then Taylor to x^11 (error under 1e-7)
    int32_t k = (int32_t)(t < 0 ? t - 0.5f : t + 0.5f);
    t -= (float)k;  // -0.5..0.5
    if (t > 0.25f) t = 0.5f - t;
    if (t < -0.25f) t = -0.5f - t;
    float x = 2 * PI * t, x2 = x * x;
    return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110)))));
}

float genwave_exp(float x) {  // x = k ln2 + r, |r| <= ln2/2: e^r by Taylor to r^7, then 2^k in the exponent bits
    if (x < -87) return 0;
    int32_t k = (int32_t)(x / LN2 + (x < 0 ? -0.5f : 0.5f));
    float r = x - (float)k * LN2;
    float e = 1 + r * (1 + r / 2 * (1 + r / 3 * (1 + r / 4 * (1 + r / 5 * (1 + r / 6 * (1 + r / 7))))));
    uint32_t b = (uint32_t)(k + 127) << 23;
    float s;
    memcpy(&s, &b, sizeof s);
    return e * s;
}

float genwave_ln(float x) {  // x = m 2^e with m in [0.71, 1.42): ln m = 2 atanh((m-1)/(m+1)) to the 9th power
    uint32_t b;
    memcpy(&b, &x, sizeof b);
    int32_t e = (int32_t)(b >> 23) - 127;
    b = (b & 0x007FFFFFU) | 0x3F800000U;
    float m;
    memcpy(&m, &b, sizeof m);
    if (m > 1.41421356f) {
        m /= 2;
        e++;
    }
    float s = (m - 1) / (m + 1), s2 = s * s;
    return (float)e * LN2 + 2 * s * (1 + s2 * (1.0f / 3 + s2 * (1.0f / 5 + s2 * (1.0f / 7 + s2 / 9))));
}

static float sqrt_f(float x) { return x > 0 ? genwave_exp(0.5f * genwave_ln(x)) : 0; }

// J0 and Y0 by Abramowitz and Stegun 9.4.1-9.4.3 (errors under 5e-8 and 1.6e-8)
static float poly_small(float y, const float *c) {  // y = (x/3)^2, six coefficients after the constant
    return c[0] + y * (c[1] + y * (c[2] + y * (c[3] + y * (c[4] + y * (c[5] + y * c[6])))));
}

static const float J0_SMALL[7] = {1, -2.2499997f, 1.2656208f, -0.3163866f, 0.0444479f, -0.0039444f, 0.0002100f};
static const float Y0_SMALL[7] = {0.36746691f, 0.60559366f, -0.74350384f, 0.25300117f, -0.04261214f, 0.00427916f,
                                  -0.00024846f};
static const float F0[7] = {0.79788456f, -0.00000077f, -0.00552740f, -0.00009512f, 0.00137237f, -0.00072805f,
                            0.00014476f};
static const float T0[7] = {-0.78539816f, -0.04166397f, -0.00003954f, 0.00262573f, -0.00054125f, -0.00029333f,
                            0.00013558f};

static float bessel_large(float x, bool y0) {  // x >= 3: f0 x^-1/2 times cos (J0) or sin (Y0) of theta0
    float u = 3 / x;
    float f = poly_small(u, F0), th = x + poly_small(u, T0);
    return f / sqrt_f(x) * genwave_sin_turns(th / (2 * PI) + (y0 ? 0 : 0.25f));
}

float genwave_j0(float x) {
    if (x < 0) x = -x;
    if (x <= 3) return poly_small(x * x / 9, J0_SMALL);
    return bessel_large(x, false);
}

float genwave_y0(float x) {
    if (x <= 3) return 2 / PI * genwave_ln(x / 2) * genwave_j0(x) + poly_small(x * x / 9, Y0_SMALL);
    return bessel_large(x, true);
}

float genwave_raw(int w, float p) {
    switch (w) {
    case GENWAVE_STAIR_UP: return (float)(int)(p * 8) / 7;
    case GENWAVE_STAIR_DN: return 1 - (float)(int)(p * 8) / 7;
    case GENWAVE_STAIR_UD: {
        int k = (int)(p * 10);
        return (float)(k <= 5 ? k : 10 - k) / 5;
    }
    case GENWAVE_EXP_RISE: return 1 - genwave_exp(-5 * p);
    case GENWAVE_EXP_FALL: return genwave_exp(-5 * p);
    case GENWAVE_LOG: return genwave_ln(1 + 99 * p);
    case GENWAVE_SINC: {
        float t = 10 * (p - 0.5f);  // five zero crossings each side
        return t > -1e-4f && t < 1e-4f ? 1 : genwave_sin_turns(t / 2) / (PI * t);
    }
    case GENWAVE_GAUSS: {
        float u = (p - 0.5f) / 0.125f;
        return genwave_exp(-u * u / 2);
    }
    case GENWAVE_LORENTZ: {
        float u = (p - 0.5f) / 0.05f;
        return 1 / (1 + u * u);
    }
    case GENWAVE_HSINE: {
        float s = genwave_sin_turns(p);
        return s > 0 ? s : 0;
    }
    case GENWAVE_AMP_ALT: return p * genwave_sin_turns(10 * p);
    case GENWAVE_ATT_ALT: return (1 - p) * genwave_sin_turns(10 * p);
    case GENWAVE_BESSEL_J: return genwave_j0(30 * p);
    case GENWAVE_BESSEL_Y: return genwave_y0(0.2f + 29.8f * p);
    default: return 0.5f;
    }
}

// Each shape's lowest and highest value over the period (tests/test_genwave.c checks them against 8192 points)
const float genwave_range[GENWAVE_COUNT][2] = {
    [GENWAVE_STAIR_UP] = {0, 1},
    [GENWAVE_STAIR_DN] = {0, 1},
    [GENWAVE_STAIR_UD] = {0, 1},
    [GENWAVE_EXP_RISE] = {0, 0.99326205f},  // 1 - e^-5
    [GENWAVE_EXP_FALL] = {0.00673795f, 1},
    [GENWAVE_LOG] = {0, 4.60517019f},  // ln 100
    [GENWAVE_SINC] = {-0.21723363f, 1},
    [GENWAVE_GAUSS] = {0.00033546f, 1},  // e^-8
    [GENWAVE_LORENTZ] = {0.00990099f, 1},  // 1/101
    [GENWAVE_HSINE] = {0, 1},
    [GENWAVE_AMP_ALT] = {-0.975f, 0.925f},
    [GENWAVE_ATT_ALT] = {-0.925f, 0.975f},
    [GENWAVE_BESSEL_J] = {-0.40275940f, 1},
    [GENWAVE_BESSEL_Y] = {-1.08110532f, 0.52078641f},
};

float genwave_value(int w, float p) {
    if (w < 0 || w >= GENWAVE_COUNT) return 0.5f;
    float v = (genwave_raw(w, p) - genwave_range[w][0]) / (genwave_range[w][1] - genwave_range[w][0]);
    return v < 0 ? 0 : v > 1 ? 1 : v;
}
