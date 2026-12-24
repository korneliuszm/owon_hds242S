#include "sinc.h"

#include "sinc_coef.h"  // its table goes past the fast flash (ld/app.ld.in): read only where no pass shows the view yet

_Static_assert(SINC_POINTS == SINC_TAPS && SINC_STEPS == SINC_PHASES, "the gateware's filter");

// What point i counts at a step, 1/512: the second half of the steps is the first turned round
static int32_t weight(unsigned step, unsigned i) {
    return step > SINC_STEPS / 2U ? sinc_coef[SINC_STEPS - step][SINC_POINTS - 1U - i] : sinc_coef[step][i];
}

int16_t sinc_value(const int16_t p[SINC_POINTS], unsigned step) {
    int32_t s = 1 << (SINC_SHIFT - 1);
    for (unsigned i = 0; i < SINC_POINTS; i++) s += weight(step, i) * p[i];  // at most 1080 x 2^15
    s = s >= 0 ? s >> SINC_SHIFT : ~(~s >> SINC_SHIFT);  // rounded down, as the gateware
    return (int16_t)(s > INT16_MAX ? INT16_MAX : s < INT16_MIN ? INT16_MIN : s);
}
