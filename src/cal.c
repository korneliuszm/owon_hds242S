// Step for step as tools/re/calformulas.py: C truncation, float where stock uses single precision.
#include "cal.h"

#include "hot.h"

static uint16_t u16(const uint8_t *r, uint32_t off) { return (uint16_t)(r[off] | r[off + 1] << 8); }
static int16_t s16(const uint8_t *r, uint32_t off) { return (int16_t)u16(r, off); }
static int32_t s32(const uint8_t *r, uint32_t off) {
    return (int32_t)((uint32_t)u16(r, off) | (uint32_t)u16(r, off + 2) << 16);
}

static bool in(long v, long lo, long hi) { return v >= lo && v <= hi; }

// Cortex-M sdiv: truncates toward zero, x / 0 = 0
static long long cdiv(long long a, long long b) { return b == 0 ? 0 : a / b; }
static long long cmod(long long a, long long b) { return a - b * cdiv(a, b); }

// Model switches stock tests on the string at +0x3C (08016A64 ... 08016C68)
static bool model_has(const uint8_t *r, char c) {
    for (uint32_t i = 0x3C; i < 0x50 && r[i]; i++) {
        if (r[i] == c) return true;
    }
    return false;
}
static bool has_ls(const uint8_t *r) {  // "_LS" after position 3
    for (uint32_t i = 0x3C + 4; i + 2 < 0x50 && r[i]; i++) {
        if (r[i] == '_' && r[i + 1] == 'L' && r[i + 2] == 'S') return true;
    }
    return false;
}
static bool is_20(const uint8_t *r) { return r[0x40] == '2' && r[0x41] == '0'; }
static bool is_10(const uint8_t *r) { return r[0x40] == '1' && r[0x41] == '0'; }

// The second ADC half's trim with one channel on: reg 5A = 59 + this. Stock (V3.3.3 to V8) takes it only where +0x1E6 is 55,
// else both halves get 59; without the byte the word can be anything (0xF70F on an HDS272S, issue #15)
int16_t cal_half_trim(const uint8_t *r) { return r[0x1E6] == 0x55 ? s16(r, 0x668) : 0; }

// Front end (fpga-registers.md, "Calibration record"): 2 bytes per range, range 0 = 10 mV ... 9 = 10 V
static bool front_ok(const uint8_t *r) {
    for (uint32_t k = 0; k < 10; k++) {
        if (!in(u16(r, 0x282 + 2 * k), 0x300, 0x480)) return false;
        uint16_t a1 = u16(r, 0x202 + 2 * k), b1 = u16(r, 0x242 + 2 * k);
        uint16_t a2 = u16(r, 0x222 + 2 * k), b2 = u16(r, 0x262 + 2 * k);
        if (!in(a1, 0x2000, 0x6000) || !in(b1, 0x2000, 0x6000) || a1 <= b1) return false;
        if (!in(a2, 0x2000, 0x6000) || !in(b2, 0x2000, 0x6000) || a2 <= b2) return false;
    }
    return in(cal_half_trim(r), -64, 64) && in(s16(r, 0x4B0), -64, 64) && in(s16(r, 0x4B8), -64, 64) &&
           r[0x1EA] != 0xFF;
}

// Generator: 1-4 ranges, each a rising pair of points above the last; offset points with distinct mV
static bool gen_ok(const uint8_t *r) {
    uint16_t n = u16(r, 0x46A);
    if (!in(n, 1, 4)) return false;
    long last_x = -1;
    for (uint32_t k = 0; k < n; k++) {
        uint16_t x0 = u16(r, 0x476 + 8 * k), y0 = u16(r, 0x478 + 8 * k);
        uint16_t x1 = u16(r, 0x47A + 8 * k), y1 = u16(r, 0x47C + 8 * k);
        if (u16(r, 0x46C + 2 * k) == 0xFFFF || x0 <= last_x || x1 <= x0 || y1 <= y0 || y1 == 0xFFFF) return false;
        last_x = x1;
    }
    int32_t ox0 = s32(r, 0x4A0), oy0 = s32(r, 0x4A4), ox1 = s32(r, 0x4A8), oy1 = s32(r, 0x4AC);
    if (!in(ox0, -10000, 10000) || !in(ox1, -10000, 10000) || ox1 <= ox0) return false;
    if (!in(oy0, 0, 0xFFFF) || !in(oy1, 0, 0xFFFF) || oy0 == oy1) return false;
    for (uint32_t off = 0x1EC; off <= 0x1F8; off += 2) {
        if (!in(s16(r, off), -5000, 5000)) return false;
    }
    return true;
}

// Rows 0-2, 36 (coarse, fine) entries each; stock zeroes anything beyond +-5000 in its calibration mode
static bool tdelay_ok(const uint8_t *r) {
    if (is_10(r) || (has_ls(r) && is_20(r))) return false;  // branches not modelled (calformulas.py)
    for (uint32_t off = 0x2BA; off < 0x2BA + 3 * 0x90; off += 2) {
        if (!in(s16(r, off), -5000, 5000)) return false;
    }
    return true;
}

SLOW unsigned cal_check(const uint8_t *r) {
    static const char id[4] = {'H', 'D', 'S', '2'};  // series at +0, model at +0x3C ("HDS200", "HDS2-25-2S_1")
    bool id_ok = true;
    for (unsigned i = 0; i < 4; i++) id_ok = id_ok && r[i] == id[i] && r[0x3C + i] == id[i];
    if (!id_ok) {
        return CAL_BAD_ID | CAL_BAD_FRONT | CAL_BAD_GEN | CAL_BAD_TDELAY;
    }
    return (front_ok(r) ? 0U : CAL_BAD_FRONT) | (gen_ok(r) ? 0U : CAL_BAD_GEN) | (tdelay_ok(r) ? 0U : CAL_BAD_TDELAY);
}

// ---- generator: 54, 5B, 56 (0801E554) ----

static const struct {
    double edge_uhz;
    uint16_t lo, hi, span;  // record words at this edge and the next; span in 10 kHz units
} bands[] = {
    {25e12, 0x1F8, 0x1EC, 500}, {20e12, 0x1F6, 0x1F8, 500}, {15e12, 0x1F4, 0x1F6, 500},
    {10e12, 0x1F2, 0x1F4, 500}, {5e12, 0x1F0, 0x1F2, 500},  {1e12, 0x1EE, 0x1F0, 400},
};

SLOW static float flatness(const uint8_t *r, double f_uhz, int top_mhz) {
    if (top_mhz == 30 && !(f_uhz <= 29999999999999.0)) return (float)s16(r, 0x1EC);
    if (top_mhz == 25 && !(f_uhz <= 24999999999999.0)) return (float)s16(r, 0x1F8);  // likely (0801F2AA)
    for (unsigned i = top_mhz == 30 ? 0 : 1; i < sizeof bands / sizeof bands[0]; i++) {
        if (!(f_uhz <= bands[i].edge_uhz - 1)) {
            double frac = (f_uhz - bands[i].edge_uhz) / 1e10;
            float step = (float)(s16(r, bands[i].hi) - s16(r, bands[i].lo));
            return (float)((double)s16(r, bands[i].lo) + frac * ((double)step / bands[i].span));
        }
    }
    return 0.0f;
}

long cal_gen_floor_mv(const uint8_t *r) { return (long)u16(r, 0x476); }

SLOW void cal_gen(const uint8_t *r, long amp_mv, long off_mv, double freq_hz, unsigned load_ohm, bool on,
             struct cal_gen *g) {
    double d = load_ohm ? (double)load_ohm / (double)(load_ohm + 50U) : 1.0;  // 080182E4: 50-ohm source
    long amp = (long)(amp_mv / d), off = (long)(off_mv / d);
    uint32_t n = u16(r, 0x46A);
    uint32_t i = 2 * n;
    for (uint32_t k = 0; k < 2 * n; k++) {
        if (u16(r, 0x476 + 4 * k) >= amp) {
            i = k;
            break;
        }
    }
    long long dac;
    if (i % 2 == 0) {
        dac = u16(r, 0x478 + 4 * i);
    } else {
        long long x0 = u16(r, 0x476 + 4 * (i - 1)), y0 = u16(r, 0x478 + 4 * (i - 1));
        long long x1 = u16(r, 0x476 + 4 * i), y1 = u16(r, 0x478 + 4 * i);
        dac = cdiv((amp - x0) * (y1 - y0), x1 - x0) + y0;
    }
    double f_uhz = freq_hz * 1e6;
    if (r[0x7E] == 1) {  // multiplicative flatness, in 0.01 % (this unit)
        float c = flatness(r, f_uhz, 30);
        dac = (long long)((double)(float)dac * ((double)c / 10000 + 1.0));
    } else {  // additive above 500 mV (likely, not reachable on this unit)
        float c = flatness(r, f_uhz, model_has(r, 'E') || model_has(r, 'U') ? 30 : 25);
        if (amp > 500) {
            float p = (float)(amp - 500) * c;
            dac += (long long)(p / 1500.0f);
        }
    }
    g->r54 = u16(r, 0x46C + 2 * (i / 2));
    g->r5b = (uint16_t)(dac < 0 ? 0 : dac > 0xFFFF ? 0xFFFF : dac);
    long long x0 = s32(r, 0x4A0), y0 = s32(r, 0x4A4), x1 = s32(r, 0x4A8), y1 = s32(r, 0x4AC);
    long long v = on ? off : 0;  // output off: the 0 V code
    g->r56 = (uint16_t)(cdiv((v - x0) * (y1 - y0), x1 - x0) + y0);
    g->range = (int)(i / 2);
    g->amp_mv = amp;
    g->off_mv = off;
}

// ---- trigger-delay compensation 22/23 and 24 (08038EA4, fine start 0803B758) ----

static const uint8_t sb_table[] = {0, 1, 2, 4};  // ADC samples per FPGA clock -> row (08046DD4)
static const uint8_t interp_table[] = {0, 1, 2, 3, 4, 5, 7, 8, 10, 13, 20, 25, 40, 50, 80, 100};  // 08046D98
static const uint16_t zip_table[] = {2,   3,   4,   5,   8,   10,  13,  20,   25,   40,   50,
                                     80,  100, 125, 200, 250, 400, 500, 800, 1000, 1250, 2000};  // 08046DA8

static int index_of8(const uint8_t *t, unsigned n, uint32_t v) {
    for (unsigned i = 0; i < n; i++) {
        if (t[i] == v) return (int)i;
    }
    return -1;
}

// (coarse, fine) as stock reads them, after the overrides it writes into its RAM copy (08039186, 08039210)
static bool entry(const uint8_t *r, unsigned row, unsigned idx, int16_t *coarse, int16_t *fine) {
    uint32_t base = row == 3 ? 0x53C : row == 4 ? 0x5CC : 0x2BA + 0x90 * row;
    uint32_t off = base + 4 * idx;
    if (off + 4 > CAL_REC_LEN) return false;
    if (row == 3 && !has_ls(r) && off == 0x5C0) {
        *coarse = -57;
        *fine = 0;
    } else if (row <= 2 && !(has_ls(r) && is_20(r)) && off == 0x466) {
        *coarse = -31;
        *fine = 22;
    } else {
        *coarse = s16(r, off);
        *fine = s16(r, off + 2);
    }
    return true;
}

static long fine_start(const uint8_t *r, double rate, uint32_t zip, uint32_t interp, int hoff) {
    float cps = interp > 1 ? (float)interp : (float)(1.0 / zip);  // columns per sample (20001BF4)
    if (!(cps > 1.1f)) return 0;
    double sb = 8.0 / (1000.0 / (double)(float)rate);
    long long n = (long long)((double)cps * sb);
    if (has_ls(r) && is_20(r)) return (long)((double)(0 - cmod(1000000 + hoff - 1, n)) + (double)cps * sb);
    if (hoff < -150) {
        long long fine = -(n - cmod(hoff + 150 < 0 ? -(hoff + 150) : hoff + 150, n));
        return (long)((fine < 0 ? -fine : fine) == n ? 0 : fine);
    }
    long long fine = -(n - cmod(150 - hoff, n));
    if (fine == -n) fine = 0;
    if (sb > 1.0 && (n == 20 || n == 4)) fine += (long long)cps;
    return (long)fine;
}

bool cal_tdelay(const uint8_t *r, double rate, uint32_t zip, uint32_t interp, bool depth8k, int hoff,
                struct cal_tdelay *t) {
    if (is_10(r)) return false;  // model "10" adds +-1 steps that are not modelled
    uint32_t s = (uint32_t)(8.0 / (1000.0 / (double)(float)rate));
    int row = index_of8(sb_table, sizeof sb_table, s);
    if (row < 0) row = 4;
    int idx;
    if (zip < 2) {
        int k = index_of8(interp_table, sizeof interp_table, interp);
        idx = 22 + (k < 0 ? 16 : k);
    } else {
        idx = 22;
        for (unsigned k = 0; k < sizeof zip_table / sizeof zip_table[0]; k++) {
            if (zip_table[k] == zip) {
                idx = (int)k;
                break;
            }
        }
    }
    int16_t coarse, fine;
    if (!entry(r, (unsigned)row, (unsigned)idx, &coarse, &fine)) return false;
    if (zip >= 2) fine = 0;  // stock zeroes it in RAM (080391F2)
    int16_t start = interp < 2 ? (int16_t)(int32_t)(0.0f - (float)zip * 8) : 0;
    int16_t c = (int16_t)(start + coarse);
    if (depth8k) c = (int16_t)(c - 16);
    t->shift = c;
    t->r24 = (uint16_t)(fine_start(r, rate, zip, interp, hoff) + fine);
    t->row = (uint8_t)row;
    t->idx = (uint8_t)idx;
    return true;
}

// ---- trigger level 33-36 (08021278) ----

// The level in microvolts, as stock keeps it (an integer mV level gives the same counts as before)
int cal_trig_counts(long long level_uv, long vdiv_mv) {
    return (int)(float)((double)level_uv / 1e6 / ((double)vdiv_mv / 1000.0) * 25);
}

void cal_trig(long long level_uv, long vdiv_mv, int pos, bool falling, int16_t *upper, int16_t *lower) {
    int l = cal_trig_counts(level_uv, vdiv_mv) + pos;
    l = l < -100 ? -100 : l > 100 ? 100 : l;  // likely: stock clamps the level to the screen (+-4 div)
    *upper = (int16_t)(falling ? l + 12 : l);
    *lower = (int16_t)(falling ? l : l - 12);
}

// ---- measurement comparators D6-D9, F2/F3 (08045528) ----

void cal_period_levels(int16_t max, int16_t min, int16_t *upper, int16_t *lower) {
    int mid = (max + min) / 2;  // truncated toward zero, as stock's add-sign-bit and shift
    *upper = (int16_t)(mid + 4);
    *lower = (int16_t)(mid - 4);
}

uint16_t cal_edge_levels(uint16_t e8) {
    int hi = (int8_t)(uint8_t)e8, lo = (int8_t)(uint8_t)(e8 >> 8);
    int d = (int16_t)((hi - lo) / 10);
    uint8_t h = (uint8_t)(int8_t)(hi - d), l = (uint8_t)(int8_t)(lo + d);
    return (uint16_t)(h | l << 8);
}
