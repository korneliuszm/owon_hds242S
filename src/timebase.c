// Stock's timebase list: names from 08020A8C (its RAM table 20001B58), dividers and trigger-delay values from
// out/firmware/sweep-timebase.txt (emulated); every one checked on the scope (Tools-Bench tbcheck.py, 2026-12-02).
#include "timebase.h"

#include "hot.h"

#define FAST_LAST 8U  // 2 us
#define ROLL_FIRST 22U  // 100 ms: reg 26 = 1 (08041404)
#define ROLL_START 0x7CFU  // reg 1C in roll mode, as logged

static const struct {
    const char *name;
    uint64_t ns;
    uint32_t div;   // reg 12/13 as stock writes it: 500 ms-2 s are one below 125 MS/s / rate (float truncation)
    int16_t r22;    // stock's 22 and 24 on this unit (one channel, 8K): only used without a usable record
    uint16_t r24;
} tbs[TIMEBASE_COUNT] = {
    {"5.0ns", 5, 1, -66, 0xFFFA},
    {"10ns", 10, 1, -55, 0x0005},
    {"20ns", 20, 1, -76, 0},
    {"50ns", 50, 1, -137, 0},
    {"100ns", 100, 1, -46, 0},
    {"200ns", 200, 1, -49, 0},
    {"500ns", 500, 1, -64, 0},
    {"1.0us", 1000, 1, -93, 0},
    {"2.0us", 2000, 1, -154, 0},
    {"5.0us", 5000, 1, -177, 0},
    {"10us", 10000, 2, -177, 0},
    {"20us", 20000, 5, -147, 0},
    {"50us", 50000, 10, -177, 0},
    {"100us", 100000, 25, -147, 0},
    {"200us", 200000, 50, -147, 0},
    {"500us", 500000, 125, -147, 0},
    {"1.0ms", 1000000, 250, -147, 0},
    {"2.0ms", 2000000, 500, -147, 0},
    {"5.0ms", 5000000, 1250, -147, 0},
    {"10ms", 10000000, 2500, -147, 0},
    {"20ms", 20000000, 5000, -147, 0},
    {"50ms", 50000000, 12500, -147, 0},
    {"100ms", 100000000, 25000, -147, 0},
    {"200ms", 200000000, 50000, -147, 0},
    {"500ms", 500000000, 124999, -147, 0},
    {"1.0s", 1000000000ULL, 249999, -147, 0},
    {"2.0s", 2000000000ULL, 499999, -147, 0},
    {"5.0s", 5000000000ULL, 1250000, -147, 0},
    {"10s", 10000000000ULL, 2500000, -147, 0},
};

// ---- fine timebases ----

#define FINE_M 0x3FFU
#define FINE_E_SHIFT 10U
#define FINE_E_MAX 10U

static uint64_t pow10u(unsigned e) {
    uint64_t p = 1;
    while (e--) p *= 10U;
    return p;
}

static uint64_t fine_ns(unsigned t) {
    unsigned m = t & FINE_M, e = (t & ~TIMEBASE_FINE) >> FINE_E_SHIFT;
    return e > FINE_E_MAX ? 0 : (uint64_t)m * pow10u(e) / 100U;
}

bool timebase_is_fine(unsigned t) { return (t & TIMEBASE_FINE) != 0; }

bool timebase_valid(unsigned t) { return t < TIMEBASE_COUNT || (timebase_is_fine(t) && timebase_of_ns(fine_ns(t)) == t); }

SLOW unsigned timebase_of_ns(uint64_t ns) {
    if (ns < TIMEBASE_NS_MIN) ns = TIMEBASE_NS_MIN;
    if (ns > TIMEBASE_NS_MAX) ns = TIMEBASE_NS_MAX;
    unsigned e = 0;  // ns = m x 10^e / 100, m 100-999, rounded half up
    while (ns >= pow10u(e + 1U)) e++;
    uint64_t q = e >= 2U ? pow10u(e - 2U) : 1U;
    ns = (ns + q / 2U) / q * q;
    if (ns >= pow10u(e + 1U)) e++;  // 9995 rounded to 10000
    for (unsigned i = 0; i < TIMEBASE_COUNT; i++) {
        if (tbs[i].ns == ns) return i;
    }
    return TIMEBASE_FINE | e << FINE_E_SHIFT | (unsigned)(ns * 100U / pow10u(e));
}

uint64_t timebase_ns(unsigned i) { return i < TIMEBASE_COUNT ? tbs[i].ns : timebase_valid(i) ? fine_ns(i) : 0; }

unsigned timebase_nearest(unsigned t) {
    if (t < TIMEBASE_COUNT || !timebase_valid(t)) return t < TIMEBASE_COUNT ? t : TIMEBASE_BOOT;
    uint64_t ns = fine_ns(t);
    unsigned i = 0;
    while (i + 1U < TIMEBASE_COUNT && tbs[i + 1U].ns <= ns) i++;
    // by ratio: ns / a against b / ns (the squares pass 2^64)
    float f = (float)ns;
    return i + 1U < TIMEBASE_COUNT && f * f > (float)tbs[i].ns * (float)tbs[i + 1U].ns ? i + 1U : i;
}

// The grid's step at n: 1 below 100 ns, else a unit of the second significant digit
static uint64_t quantum(uint64_t n) {
    uint64_t q = 1;
    while (n >= 100U) n /= 10U, q *= 10U;
    return q;
}

SLOW unsigned timebase_fine_step(unsigned t, bool up) {
    uint64_t ns = timebase_ns(t);
    if (!ns) return t;
    if (up) {
        uint64_t q = quantum(ns);
        ns = (ns / q + 1U) * q;
    } else {
        uint64_t q = quantum(ns - 1U);
        ns = (ns - 1U) / q * q;
    }
    return timebase_of_ns(ns);
}

// "3.47us": 3 significant digits and the unit, ".0" kept below 10 as stock's names
static const char *fine_name(uint64_t ns) {
    static char bufs[4][8];
    static unsigned next;
    char *b = bufs[next++ % 4U], *p = b;
    static const char *const units[] = {"ns", "us", "ms", "s"};
    unsigned u = 0;
    uint64_t div = 1;
    while (u < 3U && ns >= div * 1000U) div *= 1000U, u++;
    uint64_t whole = ns / div;
    unsigned frac = (unsigned)((ns % div) * 1000U / div);
    char d[4];
    int n = 0;
    do d[n++] = (char)('0' + whole % 10U); while ((whole /= 10U) != 0);
    while (n) *p++ = d[--n];
    if (frac || ns / div < 10U) {
        *p++ = '.';
        unsigned k = 100;
        do {
            *p++ = (char)('0' + frac / k % 10U);
            frac %= k;
            k /= 10U;
        } while (frac && k);
    }
    for (const char *s = units[u]; *s; s++) *p++ = *s;
    *p = '\0';
    return b;
}

const char *timebase_name(unsigned i) {
    if (i < TIMEBASE_COUNT) return tbs[i].name;
    return timebase_valid(i) ? fine_name(fine_ns(i)) : "?";
}

double timebase_seconds(unsigned i) { return (double)timebase_ns(i) * 1e-9; }
bool timebase_fast(unsigned i) { return i < TIMEBASE_COUNT ? i <= FAST_LAST : timebase_ns(i) <= tbs[FAST_LAST].ns; }
bool timebase_roll(unsigned i) { return timebase_ns(i) >= tbs[ROLL_FIRST].ns; }
bool timebase_forced_roll(unsigned i) { return timebase_ns(i) >= tbs[TIMEBASE_ROLL_FORCE_FIRST].ns; }

static uint16_t mul_of(unsigned i, bool one) { return timebase_fast(i) && one ? 2 : 1; }

// A fine timebase's divider, rounded down: 8000 samples (ACQ:MDEP) span 16 divisions, fewer at the small dividers
// (8.1 at 7.9 us/div, less than the screen's 12)
static uint32_t div_of(unsigned i) {
    if (i < TIMEBASE_COUNT) return tbs[i].div;
    uint64_t d = timebase_ns(i) / 4000U;
    return d ? (uint32_t)d : 1U;
}

// Nominal rate in mSa/s: 125 MS/s x mul / div to 3 significant digits, which undoes the dividers' -1
static uint64_t rate_milli(unsigned i, bool one) {
    if (!timebase_valid(i)) return 0;
    uint64_t r = 125000000000ULL * mul_of(i, one) / div_of(i), p = 1;
    while (r / p >= 1000U) p *= 10U;
    return (r + p / 2U) / p * p;
}

double timebase_rate(unsigned i, bool one) { return (double)rate_milli(i, one) / 1000.0; }

// Screen: 12 div, 300 columns; the window is centred on the record (start = depth/2 - n/2 - 1), as logged
void timebase_acq(unsigned i, bool one, struct timebase_acq *a) { timebase_acq_roll(i, one, timebase_roll(i), a); }

void timebase_acq_roll(unsigned i, bool one, bool roll, struct timebase_acq *a) {
    if (!timebase_valid(i)) i = TIMEBASE_BOOT;
    uint16_t mul = mul_of(i, one);
    uint64_t n = rate_milli(i, one) * timebase_ns(i) * 12U / 1000000000ULL;  // samples on screen, in 1/1000
    a->div = div_of(i);
    a->mul = mul;
    a->rate_msps = 125.0 * mul / a->div;
    a->roll = roll;
    a->start = a->roll ? ROLL_START : (uint32_t)((TIMEBASE_DEPTH * 1000ULL - n) / 2000U - 1U);
    if (n >= 600000U) {  // two or more samples per column
        a->step = (uint32_t)((n + 299999U) / 300000U);  // 2.5 samples a column (500 ns, two channels): 3, as stock
        a->interp = 1;
    } else {
        a->step = 1;
        a->interp = (uint16_t)(n ? 300000U / n : 1U);
    }
    a->count = a->step == 1 ? 300 : 600;
    a->pre = mul == 2 ? 0xFBE : 0xFBF;  // 250 MS/s: one less before, one more after the trigger
    a->post = mul == 2 ? 0xFC2 : 0xFC1;
}

SLOW int timebase_find(double s) {
    for (unsigned i = 0; i < TIMEBASE_COUNT; i++) {
        double t = timebase_seconds(i);
        if (s > t * 0.999 && s < t * 1.001) return (int)i;
    }
    return -1;
}

// ---- horizontal position (docs/re/horizontal-position.md) ----

// Single-precision steps as stock makes them: a volatile result keeps the compiler from fusing or widening
static float f32mul(float a, float b) {
    volatile float r = a * b;
    return r;
}

static float f32div(float a, float b) {
    volatile float r = a / b;
    return r;
}

// f0 = nominal samples per column (2.5 at 500 ns, two channels), f4 its inverse; stock's own at 5 ns, 200 ns and
// 2 us read differently on the scope (horizontal-position.md, open questions)
static void spc(unsigned i, bool one, float *f0, float *f4) {
    *f0 = (float)((double)rate_milli(i, one) * (double)timebase_ns(i) * 12.0 / 1e9 / 300000.0);
    *f4 = f32div(1.0f, *f0);
}

uint64_t timebase_col_ps(unsigned i) { return timebase_ns(i) * 40U; }  // s/div / 25, in ps

bool timebase_interp(unsigned i, bool one) {
    struct timebase_acq a;
    timebase_acq(i, one, &a);
    return a.step == 1 && a.interp > 1;
}

// Stock's 08020E1C, HDS25S branch: D' = D + 2 x (48 - D/2 mod 48); s = ADC samples per 125 MHz clock
void timebase_trigger(unsigned i, bool one, unsigned depth, int32_t h, uint32_t *pre, uint32_t *post) {
    float f0, f4;
    spc(i, one, &f0, &f4);
    struct timebase_acq a;
    timebase_acq(i, one, &a);
    int32_t s = a.div == 1 ? a.mul : 0;
    int32_t half = (int32_t)(depth / 2), dp = (int32_t)depth + 2 * (48 - half % 48);
    double x = dp / 2.0;
    if (f4 > 0.9f) {  // one column per sample or finer
        int32_t n = (int32_t)f4, r = n - (n ? 150 % n : 150) + 1;
        x -= (double)f32div((float)(h + r), f4);
        int32_t m = (int32_t)f32mul(f4, (float)s);
        if (m == 0 || 150 % m == 0) x += 1.0;
    } else {
        x -= (double)f32mul((float)h, f0) + 1.0;
    }
    int64_t p = (int64_t)x;
    if (s > 1) p = p / s * s;
    if (p > dp) p = dp;
    *post = (uint32_t)(dp - p);
    *pre = p < 0 ? 0U : (uint32_t)p;
}

// Stock's 08016594: from half a record right of centre to 5 M samples of trigger delay, in columns
void timebase_hlimits(unsigned i, bool one, unsigned depth, int32_t *lo, int32_t *hi) {
    float f0, f4;
    spc(i, one, &f0, &f4);
    *lo = -(int32_t)f32div((float)(depth / 2), f0);
    *hi = (int32_t)f32div(5000000.0f, f0);
}

// Stopped: the window over the record kept at offset H_CAP, moved to H (stock 0803FE0C and 0803B758)
SLOW void timebase_pan(unsigned i, bool one, unsigned depth, int32_t h_cap, int32_t h, struct timebase_pan *p) {
    float f0, f4;
    spc(i, one, &f0, &f4);
    double c = depth / 2.0 - 1.0;
    p->lo = (int32_t)((double)h_cap - c * (double)f4);
    p->hi = (int32_t)((double)h_cap + ((double)depth - c) * (double)f4);
    float s = (float)((double)f4 * c - 150.0 + (double)(h - h_cap));
    p->start = (int32_t)f32div(s, f4);
    int32_t col = (int32_t)s, rec = (int32_t)f32mul((float)depth, f4);  // first record column on screen, record columns
    int32_t first = col < 0 ? -col + 1 : 0, n = rec - col > 300 ? 300 : rec - col;  // no data left of it, or past the end
    int32_t last = first + n - 1;
    p->first = (uint16_t)(first > 299 ? 299 : first);
    p->last = (uint16_t)(last > 299 ? 299 : last < 0 ? 0 : last);
}

void timebase_fallback_shift(unsigned i, int32_t *r22, uint16_t *r24) {
    i = timebase_nearest(i);
    *r22 = tbs[i].r22;
    *r24 = tbs[i].r24;
}
