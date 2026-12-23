// A test's signal for the gateware's model, a period of it worked out once: the model asks for every clock, and the
// sines took a tenth of these tests' time. For periods of whole clocks, at whole and half clocks; any other t goes to at().
#ifndef GW_MEMO_H
#define GW_MEMO_H

#include <stdint.h>

#define GW_MEMO_CLOCKS 8192U

struct gw_memo {
    double period, amp, phase, duty;  // the signal in v
    unsigned n;                       // its half clocks; 0: none, or its period isn't whole or too long
    int8_t v[2U * GW_MEMO_CLOCKS];
};

// at(k, t) is the signal's value at clock t; whatever else it depends on than these four must not change
static inline int8_t gw_memo_at(struct gw_memo *m, double period, double amp, double phase, double duty,
                                int8_t (*at)(int k, double t), int k, double t) {
    if (m->period != period || m->amp != amp || m->phase != phase || m->duty != duty) {
        m->period = period, m->amp = amp, m->phase = phase, m->duty = duty;
        m->n = period >= 1 && period <= GW_MEMO_CLOCKS && period == (unsigned)period ? 2U * (unsigned)period : 0U;
        for (unsigned i = 0; i < m->n; i++) m->v[i] = at(k, i / 2.0);
    }
    uint64_t half = t >= 0 ? (uint64_t)(2 * t) : 0U;
    return m->n && (double)half == 2 * t ? m->v[half % m->n] : at(k, t);
}

#endif
