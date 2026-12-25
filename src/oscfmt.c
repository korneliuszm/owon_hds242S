#include "oscfmt.h"

#include "hot.h"

static char upper(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c; }

static bool caseeq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        if (upper(*a) != upper(*b)) return false;
    }
    return *a == *b;
}

long oscfmt_round(double v) {
    if (!(v > -2e9 && v < 2e9)) return v < 0 ? -2000000000L : 2000000000L;  // NaN too: no step matches it
    return (long)(v < 0 ? v - 0.5 : v + 0.5);
}

SLOW bool oscfmt_parse(const char *tok, const char *unit, double *v) {
    double x;
    const char *u;
    if (!scpi_param_number(tok, &x, &u)) return false;
    double scale = 1.0;
    switch (*u) {  // the units here (s, V) are no prefix letters, so a leading letter is unambiguous
    case 'n': case 'N': scale = 1e-9; u++; break;
    case 'u': case 'U': scale = 1e-6; u++; break;
    case 'm': case 'M': scale = caseeq(unit, "Hz") && caseeq(u + 1, "Hz") ? 1e6 : 1e-3; u++; break;  // SCPI: M is milli, but MHZ mega
    case 'k': case 'K': scale = 1e3; u++; break;
    case '\xC2':
        if (u[1] != '\xB5') return false;  // UTF-8 µ
        scale = 1e-6;
        u += 2;
        break;
    default: break;
    }
    if (*u && !caseeq(u, unit)) return false;
    *v = x * scale;
    return true;
}

// Stock formats its screen text (4 significant digits, e.g. "999.4Hz") and converts that back (0802E608)
static double sig4(double v) {
    double a = v < 0 ? -v : v, p = 1.0;  // a scaled by exact powers of ten into [1000, 10000)
    if (a < 1e-20 || a > 1e20) return v;
    bool down = a >= 10000.0;
    while (down ? a / p >= 10000.0 : a * p < 1000.0) p *= 10.0;
    double r = (double)(long long)((down ? a / p : a * p) + 0.5);
    r = down ? r * p : r / p;
    return v < 0 ? -r : r;
}

static double sqrt_d(double x) {  // Newton, so no libm: x >= 0
    if (x <= 0) return 0;
    double r = x > 1 ? x : 1;
    for (int i = 0; i < 60; i++) r = 0.5 * (r + x / r);
    return r;
}

#define SCREEN_LIMIT 100  // likely: +-4 div of counts on screen (stock 0801345C: half of two settings' product)
#define FREQ_MIN 2.0      // stock's lower limit for the period counter (08018458)
#define FREQ_AGREE 0.15   // the counter and the screen's period may differ by this much before the screen wins

static void sci_prefixed(scpi_out_t *out, char prefix, double v) {
    if (prefix) scpi_out_bytes(out, &prefix, 1);
    scpi_out_sci(out, sig4(v), 4);
}

static int clip(int v, char *flag, bool directional) {
    if (v > SCREEN_LIMIT) {
        *flag = '>';
        return SCREEN_LIMIT;
    }
    if (v < -SCREEN_LIMIT) {
        *flag = directional ? '<' : '>';
        return -SCREEN_LIMIT;
    }
    return v;
}

// Sum over n events in samples, n 1-40 (stock's limit), to picoseconds at the running rate
static bool width_ps(int16_t sum, int16_t n, double rate_hz, double *ps) {
    if (n < 1 || n > 40 || sum <= 0 || !rate_hz) return false;
    float samples = (float)sum / (float)n;
    *ps = (double)samples * 1e12 / rate_hz;
    return true;
}

// The gate counter's frequency (reciprocal: whole cycles over 125 MHz ticks), 0 when it has no count
static double gate_hz(const struct scope_meas *m) {
    if (m->gate_cycles < 1 || m->gate_ticks < 1 || m->gate_ticks >= SCOPE_GATE_TIMEOUT) return 0;
    return (double)m->gate_cycles * SCOPE_GATE_CLOCK_HZ / (double)m->gate_ticks;
}

bool oscfmt_gate_hz(const struct scope_meas *m, double *hz) {
    *hz = gate_hz(m);
    return *hz > 0;
}

// The frequency: the gate counter's, else the period counter's from its periods and span at the sample rate (0: none)
static double counter_hz(const struct scope_meas *m) {
    double g = gate_hz(m);
    if (g > 0) return g;
    if (m->periods < 1 || m->span < 1 || m->rate_hz <= 0) return 0;
    float per = (float)m->span / (float)m->periods;  // samples per period
    return m->rate_hz / (double)per;
}

// No frequency limit (stock: 1.2 times the model's bandwidth): only more periods than half the samples can't be counted
static bool countable(double hz, double rate_hz) { return hz > FREQ_MIN && hz <= rate_hz / 2; }

static bool agrees(double hz, double scr_hz) { return hz >= scr_hz * (1 - FREQ_AGREE) && hz <= scr_hz * (1 + FREQ_AGREE); }

// Uncertain: the counter and the screen's period disagree (the screen's value is shown), or the counter's reads had no
// majority (at most half in the agreeing group) and the screen's period does not back the value up
bool oscfmt_freq_unsure(const struct scope_meas *m) {
    if (gate_hz(m) > 0) return false;  // counted on the input itself: no aliasing, no flicker
    double hz = counter_hz(m);
    if (m->scr_hz > 0 && hz > 0) return !agrees(hz, m->scr_hz);
    return hz > 0 && m->ctr_reads && (unsigned)m->ctr_group * 2U <= m->ctr_reads;
}

// The hardware counter alone (MEAS:FCNT?): no screen fallback, so a script sees what the counter says and how sure it is
bool oscfmt_counter(const struct scope_meas *m, double *hz, const char **quality, unsigned *group) {
    double f = gate_hz(m);
    if (f > 0) {
        *hz = f;
        *group = 1;
        *quality = "CLEAN";  // one gate, exact to a tick
        return true;
    }
    f = counter_hz(m);
    if (!countable(f, m->rate_hz)) return false;
    *hz = f;
    *group = m->ctr_group;
    if (!m->ctr_reads) *quality = "UNVERIFIED";                                 // one read, nothing to compare
    else if (m->scr_hz > 0 && !agrees(f, m->scr_hz)) *quality = "UNCERTAIN";   // the screen's period says otherwise
    else if (m->ctr_group == m->ctr_reads) *quality = "CLEAN";                  // every read agreed
    else if ((unsigned)m->ctr_group * 2U > m->ctr_reads) *quality = "FILTERED";  // a majority agreed
    else *quality = "UNCERTAIN";
    return true;
}

bool oscfmt_measure_value(enum oscfmt_item item, const struct scope_meas *m, double *v, char *flag) {
    double v_per_count = m->mv / 25.0 / 1000.0;
    *flag = 0;
    switch (item) {
    case OSCFMT_MAX:
        *v = (clip(m->max, flag, true) - m->pos) * v_per_count;
        return true;
    case OSCFMT_MIN:
        *v = (clip(m->min, flag, true) - m->pos) * v_per_count;
        return true;
    case OSCFMT_PKPK: {
        int hi = clip(m->max, flag, false), lo = clip(m->min, flag, false);
        *v = (hi - lo) * v_per_count;
        return true;
    }
    case OSCFMT_VAMP:  // stock keeps the low byte, unsigned (08038810)
        *v = (m->vamp & 0xFFU) * v_per_count;
        return true;
    case OSCFMT_AVERAGE:  // sum over the 600 screen values (08038C0C)
        *v = ((double)((float)m->avg_sum / 600.0f) - m->pos) * v_per_count;
        return true;
    case OSCFMT_RMS:  // likely relative to the position already: stock subtracts nothing (0803A034)
        *v = sqrt_d((double)((float)m->rms_sum / (m->values > 300 ? 600.0f : 300.0f))) * v_per_count;
        return true;
    case OSCFMT_FREQ:
    case OSCFMT_PERIOD: {
        // The counter's periods and span are read at different moments: at 200 ns/div and faster they flickered
        // between two values, so the screen's own period decides when the two disagree
        double hz = gate_hz(m);
        if (hz <= 0) {
            hz = counter_hz(m);
            if (m->scr_hz > 0 && !agrees(hz, m->scr_hz)) hz = m->scr_hz;
            if (!countable(hz, m->rate_hz)) return false;
        }
        *v = item == OSCFMT_FREQ ? hz : 1e12 / hz;
        return true;
    }
    case OSCFMT_PWIDTH: return width_ps(m->pw_sum, m->pw_n, m->rate_hz, v);
    case OSCFMT_NWIDTH: return width_ps(m->nw_sum, m->nw_n, m->rate_hz, v);
    case OSCFMT_RTIME: return width_ps(m->rt_sum, m->rt_n, m->rate_hz, v);
    case OSCFMT_FTIME: return width_ps(m->ft_sum, m->ft_n, m->rate_hz, v);
    case OSCFMT_DUTY: {  // positive width over both, in the same samples; else over the counter's period
        double pw, nw, hz;
        if (!width_ps(m->pw_sum, m->pw_n, m->rate_hz, &pw)) return false;
        if (width_ps(m->nw_sum, m->nw_n, m->rate_hz, &nw)) *v = 100.0 * pw / (pw + nw);
        else if ((hz = counter_hz(m)) > 0) *v = pw * hz * 1e-10;  // ps x Hz x 100 / 1e12
        else return false;
        return *v > 0 && *v < 100;
    }
    }
    return false;
}

void oscfmt_measure(scpi_out_t *out, enum oscfmt_item item, const struct scope_meas *m) {
    if (!m->on) {
        scpi_out_str(out, "OFF");
        return;
    }
    double v;
    char flag;
    if (!oscfmt_measure_value(item, m, &v, &flag)) {
        scpi_out_str(out, "  ?");
    } else if (item >= OSCFMT_FREQ) {
        scpi_out_str(out, " ");
        scpi_out_sci(out, sig4(v), 4);
    } else {
        sci_prefixed(out, flag, v);
    }
}
