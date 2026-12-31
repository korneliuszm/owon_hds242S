#include "meterfmt.h"

#include <stddef.h>
#include <string.h>

enum { SUB_DC = 0, SUB_AC = 1, SUB_OHM = 0, SUB_CONT = 1, SUB_DIODE = 2 };

struct func_info {
    const char *name;
    uint8_t fn, sub;  // byte 1 high nibble and sub-mode in U15's frames
    uint8_t base;
};
static const struct func_info funcs[METER_FUNC_COUNT] = {
    [METER_DCV] = {"DC V", 0x3, SUB_DC, BASE_V},          [METER_ACV] = {"AC V", 0x3, SUB_AC, BASE_V},
    [METER_DCMV] = {"DC mV", 0x1, SUB_DC, BASE_V},        [METER_ACMV] = {"AC mV", 0x1, SUB_AC, BASE_V},
    [METER_OHM] = {"OHM", 0xB, SUB_OHM, BASE_OHM},        [METER_CONT] = {"CONTINUITY", 0xB, SUB_CONT, BASE_OHM},
    [METER_DIODE] = {"DIODE", 0xB, SUB_DIODE, BASE_V},    [METER_CAP] = {"CAPACITANCE", 0xE, 0, BASE_F},
    [METER_DCA] = {"DC A", 0x5, SUB_DC, BASE_A},          [METER_ACA] = {"AC A", 0x5, SUB_AC, BASE_A},
    [METER_DCMA] = {"DC mA", 0x7, SUB_DC, BASE_A},        [METER_ACMA] = {"AC mA", 0x7, SUB_AC, BASE_A},
    [METER_FREQ] = {"AC Hz", 0x3, SUB_AC, BASE_HZ},
};

// Stock's :DMM:RANGE? tables (08036380 indexes them by function): DC 08047540, AC 08047560, current
// 08047554/08047574, ohms 08047580, capacitance 0804759C, diode and continuity 08047618/0804762C (" ").
static const char *const range_dcv[] = {"200mV", "2V", "20V", "200V", "1000V", NULL};
static const char *const range_acv[] = {"200mV", "2V", "20V", "200V", "750V", NULL};
static const char *const range_amps[] = {"200mA", "2A", "10A", NULL};
static const char *const range_ohm[] = {"200\xCE\xA9", "2k\xCE\xA9", "20k\xCE\xA9", "200k\xCE\xA9",
                                        "2M\xCE\xA9", "20M\xCE\xA9", "100M\xCE\xA9", NULL};
static const char *const range_cap[] = {"20nF", "20nF", "200nF", "2uF", "20uF", "200uF", "2mF", "20mF", NULL};
#define CAP_MAX_RANGE 6  // stock caps the index at 2mF unless the model string has an 'E' (08019A50, 08016B98)

uint8_t meterfmt_func_fn(enum meter_func f) { return f < METER_FUNC_COUNT ? funcs[f].fn : 0; }
uint8_t meterfmt_func_sub(enum meter_func f) { return f < METER_FUNC_COUNT ? funcs[f].sub : 0; }
const char *meterfmt_func_name(enum meter_func f) { return f < METER_FUNC_COUNT ? funcs[f].name : "?"; }
enum meter_base meterfmt_func_base(enum meter_func f) {
    return f < METER_FUNC_COUNT ? (enum meter_base)funcs[f].base : BASE_V;
}
bool meterfmt_is_current(enum meter_func f) { return f >= METER_DCA && f <= METER_ACMA; }

bool meterfmt_hazard(const struct meter_decoded *d, bool was, unsigned dc_v, unsigned ac_v) {
    if (!d->valid) return was;
    // The diode test drives its own few volts: its OL is an open junction, not an unknown voltage (owner, 2026-12-04)
    if (d->freq || meterfmt_func_base(d->func) != BASE_V || d->func == METER_DIODE) return false;
    if (d->ol) return true;
    double a = d->value < 0 ? -d->value : d->value, t = d->ac ? ac_v : dc_v;
    return a >= (was ? 0.95 * t : t);
}

bool meterfmt_hv_update(struct meterfmt_hv *h, const struct meter_decoded *d, unsigned dc_v, unsigned ac_v) {
    unsigned t = d->ac ? ac_v : dc_v;
    bool same = h->func == (uint8_t)d->func;
    bool keep = h->on && same && (t <= h->volts || !d->valid);
    if (!same || d->valid) h->volts = (uint16_t)t;
    h->on = meterfmt_hazard(d, keep, dc_v, ac_v);
    h->func = (uint8_t)d->func;
    return h->on;
}

enum meter_func meterfmt_f_key(int key, enum meter_func t, bool freq) {
    switch (key) {
    case 0: return t == METER_DCV ? METER_ACV : t == METER_ACV && freq ? METER_FREQ : METER_DCV;
    case 1: return t == METER_OHM ? METER_CONT : t == METER_CONT ? METER_DIODE : t == METER_DIODE ? METER_CAP : METER_OHM;
    case 2: return t == METER_DCA ? METER_ACA : METER_DCA;
    case 3:
        if (meterfmt_is_current(t)) return t == METER_DCMA ? METER_ACMA : METER_DCMA;
        return t == METER_DCMV ? METER_ACMV : METER_DCMV;
    default: return t;
    }
}
bool meterfmt_has_ranges(enum meter_func f) {
    return f == METER_DCV || f == METER_ACV || f == METER_DCMV || f == METER_ACMV || f == METER_OHM;
}

const char *meterfmt_jack(enum meter_func f) {
    return f == METER_DCA || f == METER_ACA ? "A jack" : f == METER_DCMA || f == METER_ACMA ? "mA jack" : 0;
}

// Byte 5 bit 2 in the volts function: the 50 Hz, 2 kHz and 1.5 MHz frames of dbscrN's HDS2102S notes, which
// stock's parser (080194E8) never reads. Those frames carry neither the DC nor the AC bit.
bool meterfmt_frame_is_freq(const uint8_t *raw) { return (raw[0] >> 4) == 0x3 && (raw[4] & 0x04); }

uint8_t meterfmt_frame_sub(const uint8_t *raw) {
    uint8_t fn = raw[0] >> 4;
    if (meterfmt_frame_is_freq(raw)) return SUB_AC;  // 05 is only taken in AC V
    if (fn == 0xB) return (raw[6] & 0x02) ? SUB_DIODE : (raw[6] & 0x08) ? SUB_CONT : SUB_OHM;  // 080198A8
    return (raw[4] & 0x01) ? SUB_DC : (raw[4] & 0x02) ? SUB_AC : SUB_DC;                       // 080197EE
}

enum meter_func meterfmt_frame_func(const uint8_t *raw) {
    uint8_t fn = raw[0] >> 4, sub = meterfmt_frame_sub(raw);
    if (meterfmt_frame_is_freq(raw)) return METER_FREQ;
    for (int f = 0; f < METER_FUNC_COUNT; f++) {
        if (funcs[f].fn == fn && (fn == 0xE || funcs[f].sub == sub)) return (enum meter_func)f;
    }
    return METER_FUNC_COUNT;
}

static const char *const *range_table(enum meter_func f) {
    switch (f) {
        case METER_DCV: case METER_DCMV: return range_dcv;
        case METER_ACV: case METER_ACMV: return range_acv;
        case METER_OHM: return range_ohm;
        case METER_CAP: return range_cap;
        case METER_DCA: case METER_ACA: case METER_DCMA: case METER_ACMA: return range_amps;
        default: return NULL;
    }
}

const char *meterfmt_range_label(enum meter_func f, uint8_t range) {
    if (f == METER_DIODE || f == METER_CONT) return " ";
    if (f == METER_DCMV || f == METER_ACMV || f == METER_DCMA || f == METER_ACMA) range = 0;  // 080199FC
    if (f == METER_DCA || f == METER_ACA) range = 2;                                         // 08019A3C
    if (f == METER_CAP && range > CAP_MAX_RANGE) range = CAP_MAX_RANGE;
    const char *const *t = range_table(f);
    if (!t) return NULL;
    for (uint8_t i = 0; t[i]; i++) {
        if (i == range) return t[i];
    }
    return NULL;
}

int meterfmt_range_next(enum meter_func f, uint8_t range, bool up) {
    bool volts = f == METER_DCV || f == METER_ACV;
    if (!volts && f != METER_OHM) return METER_RANGE_NONE;
    int r = range + (up ? 1 : -1);
    return r >= (volts ? 1 : 0) && meterfmt_range_label(f, (uint8_t)r) ? r : METER_RANGE_END;
}

void meterfmt_lcd_label(const char *label, char *out, int cap) {
    int k = 0;
    for (const char *s = label ? label : ""; *s && k + 1 < cap; s++) {
        if ((uint8_t)s[0] == 0xCE && (uint8_t)s[1] == 0xA9) {
            for (const char *o = "OHM"; *o && k + 1 < cap; o++) out[k++] = *o;
            s++;
        } else {
            out[k++] = *s;
        }
    }
    if (cap > 0) out[k] = 0;
}

// --- numbers ---------------------------------------------------------------------------------------------

static double pow10i(int n) {
    double p = 1;
    for (; n > 0; n--) p *= 10;
    for (; n < 0; n++) p /= 10;
    return p;
}

void meterfmt_fixed(char *out, int cap, double v, int decimals) {
    char d[24];
    int n = 0, k = 0;
    bool neg = v < 0;
    unsigned long long u = (unsigned long long)((neg ? -v : v) * pow10i(decimals) + 0.5);
    if (u == 0) neg = false;
    do {
        d[n++] = (char)('0' + u % 10);
        u /= 10;
    } while ((u || n <= decimals) && n < (int)sizeof d);
    if (neg && k + 1 < cap) out[k++] = '-';
    for (int i = n - 1; i >= 0 && k + 1 < cap; i--) {
        out[k++] = d[i];
        if (i == decimals && i && k + 1 < cap) out[k++] = '.';
    }
    if (cap > 0) out[k] = 0;
}

static const char *const base_names[] = {"V", "A", "OHM", "F", "Hz"};

void meterfmt_eng(char *out, int cap, double v, enum meter_base base) {
    static const char prefixes[] = "pnum kM";  // 1e-12 ... 1e6; ' ' = none
    if (v != v) {  // NaN: no readings
        if (cap > 4) memcpy(out, "----", 5);
        else if (cap > 0) out[0] = 0;
        return;
    }
    double a = v < 0 ? -v : v;
    int p = 4;  // no prefix
    while (a > 0 && p > 0 && a < pow10i((p - 4) * 3)) p--;
    while (p < 6 && a >= pow10i((p - 4) * 3 + 3)) p++;
    double m = v / pow10i((p - 4) * 3), am = m < 0 ? -m : m;
    int dec = am < 9.9995 ? 3 : am < 99.995 ? 2 : 1;
    if (am >= 999.95 && p < 6) {
        p++;
        m /= 1000;
        dec = 3;
    }
    char num[20];
    meterfmt_fixed(num, sizeof num, m, dec);
    int k = 0;
    for (const char *s = num; *s && k + 1 < cap; s++) out[k++] = *s;
    if (prefixes[p] != ' ' && k + 1 < cap) out[k++] = prefixes[p];
    for (const char *s = base_names[base]; *s && k + 1 < cap; s++) out[k++] = *s;
    if (cap > 0) out[k] = 0;
}

// log10 of 0 < X < 1e6 without libm: X = m 2^e with 1 <= m < 2, ln m = 2 atanh(z), z = (m - 1) / (m + 1) <= 1/3,
// whose series to z^11 is within 1e-7
static float log10_pos(float x) {
    int e = 0;
    while (x >= 2.0f) {
        x *= 0.5f;
        e++;
    }
    while (x < 1.0f) {
        x *= 2.0f;
        e--;
    }
    float z = (x - 1.0f) / (x + 1.0f), z2 = z * z, t = z, s = 0;
    for (int k = 1; k <= 11; k += 2) {
        s += t / (float)k;
        t *= z2;
    }
    return ((float)e * 0.693147181f + 2.0f * s) * 0.434294482f;
}

bool meterfmt_dbm(enum meter_func f, double volts, unsigned ohms, float *dbm) {
    if ((f != METER_ACV && f != METER_ACMV) || !ohms || !(volts > 0 && volts < 1e6)) return false;  // also NaN
    // 10 log10(V^2 / (R x 1e-3 W)) = 20 log10(V) - 10 log10(R x 1e-3)
    *dbm = 20.0f * log10_pos((float)volts) - 10.0f * log10_pos((float)ohms * 1e-3f);
    return true;
}

// --- decoding (stock's parser 080194E8; unit table 080465E4) ----------------------------------------------

static void set_unit(struct meter_decoded *d, const char *unit, double scale) {
    d->unit = unit;
    d->scale = scale;
}

static void decode_unit(const uint8_t *raw, struct meter_decoded *d) {
    set_unit(d, "?", 1);
    switch (d->fn) {
        case 0x1:
        case 0x3:
            if (d->freq) {  // the prefix bits are the resistance's (byte 7 bits 0 and 2)
                if (raw[6] & 0x01) set_unit(d, "kHz", 1e3);
                else if (raw[6] & 0x04) set_unit(d, "MHz", 1e6);
                else set_unit(d, "Hz", 1);
            } else if (raw[3] & 0x02) set_unit(d, "mV", 1e-3);
            else set_unit(d, "V", 1);
            break;
        case 0x5: set_unit(d, "A", 1); break;
        case 0x7: set_unit(d, "mA", 1e-3); break;
        case 0x9: set_unit(d, "uA", 1e-6); break;
        case 0xB:
            if (d->func == METER_DIODE) {
                if (raw[3] & 0x02) set_unit(d, "mV", 1e-3);
                else if (raw[5] & 0x40) set_unit(d, "uV", 1e-6);
                else set_unit(d, "V", 1);
            } else if (raw[6] & 0x01) {
                set_unit(d, "kOHM", 1e3);
            } else if (raw[6] & 0x04) {
                set_unit(d, "MOHM", 1e6);
            } else {
                set_unit(d, "OHM", 1);
            }
            break;
        case 0xE:
            if (!(raw[6] & 0x80)) break;  // stock: no unit without byte 7 bit 7
            if (raw[5] & 0x40) set_unit(d, "uF", 1e-6);
            else if (raw[5] & 0x80) set_unit(d, "nF", 1e-9);
            else set_unit(d, "mF", 1e-3);
            break;
        default: break;
    }
}

void meterfmt_decode(const uint8_t raw[METER_FRAME_LEN], struct meter_decoded *d) {
    d->fn = raw[0] >> 4;
    d->range = raw[0] & 0x0F;
    d->count = (uint16_t)((raw[1] << 8) | raw[2]);
    d->ol = d->count == 0xFFFF;
    d->negative = raw[3] & 0x01;
    d->decimals = (raw[3] & 0x08) ? 4 : (raw[3] & 0x10) ? 3 : (raw[3] & 0x20) ? 2 : 1;
    d->freq = meterfmt_frame_is_freq(raw);
    d->ac = (raw[4] & 0x02) || d->freq;
    d->autorange = (raw[5] & 0x20) || d->fn == 0xE;  // stock's AUTO flag (080199B0)
    d->chip_flag = raw[6] & 0x40;
    d->func = meterfmt_frame_func(raw);
    decode_unit(raw, d);
    d->valid = d->func != METER_FUNC_COUNT && d->unit[0] != '?' && !d->chip_flag;
    const char *label = meterfmt_range_label(d->func, d->range);
    d->range_label = label ? label : "";
    if (d->ol) {
        memcpy(d->text, "OL", 3);
        d->value = 0;
        return;
    }
    double v = d->count / pow10i(d->decimals);
    d->value = (d->negative ? -v : v) * d->scale;
    meterfmt_fixed(d->text, sizeof d->text, d->negative ? -v : v, d->decimals);
}

// --- diode beep (OpenOSC 5fb025e, diode_tones.hpp) --------------------------------------------------------

enum meter_diode_class meterfmt_diode_class(const struct meter_decoded *d) {
    if (d->func != METER_DIODE) return MD_NONE;
    if (d->ol) return MD_OPEN;
    if (!d->valid) return MD_OTHER;
    float x = (float)d->value * 1000.0f;
    int32_t mv = (int32_t)(x + (x < 0 ? -0.5f : 0.5f));  // rounded half away from zero, as std::round
    if (mv < METER_DIODE_MIN_MV || mv > METER_DIODE_MAX_MV) return MD_OTHER;
    if (mv <= METER_DIODE_SHORT_MV) return MD_SHORT;
    return mv < METER_DIODE_JUNCTION_MV ? MD_SCHOTTKY : MD_JUNCTION;
}

void meterfmt_diode_reset(struct meter_diode *t) {
    t->cand = MD_NONE;
    t->count = 0;
    t->armed = true;
}

enum meter_diode_tone meterfmt_diode_update(struct meter_diode *t, const struct meter_decoded *d, bool applicable) {
    if (!applicable) {
        t->count = 0;
        return MD_TONE_NONE;
    }
    enum meter_diode_class c = meterfmt_diode_class(d);
    if (c == MD_NONE) {
        meterfmt_diode_reset(t);
        return MD_TONE_NONE;
    }
    if (c != t->cand) {
        t->cand = (uint8_t)c;
        t->count = 0;
    }
    if (t->count < METER_DIODE_CONFIRM) t->count++;
    if (t->count != METER_DIODE_CONFIRM) return MD_TONE_NONE;
    if (c == MD_OPEN) {
        t->armed = true;
        return MD_TONE_NONE;
    }
    if (!t->armed) return MD_TONE_NONE;
    return c == MD_SHORT ? MD_TONE_SHORT : c == MD_JUNCTION ? MD_TONE_JUNCTION : c == MD_SCHOTTKY ? MD_TONE_SCHOTTKY
                                                                                                  : MD_TONE_NONE;
}

// --- session ---------------------------------------------------------------------------------------------

void meterfmt_session_reset(struct meter_session *s, enum meter_func f) {
    memset(s, 0, sizeof *s);
    s->func = f;
}

void meterfmt_session_restart(struct meter_session *s, enum meter_func f) {
    bool auto_on = s->autohold;  // a mode, like AUTO range: it stays over a change of function
    meterfmt_session_reset(s, f);
    s->autohold = auto_on;
}

void meterfmt_session_clear_stats(struct meter_session *s) {
    s->n = 0;
    s->min = s->max = s->sum = 0;
    s->by_range = false;
}

void meterfmt_session_clear_range(struct meter_session *s) {
    meterfmt_session_clear_stats(s);
    s->by_range = true;
}

static void show(struct meter_session *s) {
    if (s->ol) {
        s->shown = 0;
        memcpy(s->text, "OL", 3);
        return;
    }
    s->shown = s->raw_value - (s->rel ? s->rel_ref : 0);
    if (s->rel) meterfmt_fixed(s->text, sizeof s->text, s->shown / s->last.scale, s->last.decimals);
    else memcpy(s->text, s->last.text, sizeof s->last.text);
}

void meterfmt_session_feed(struct meter_session *s, const struct meter_decoded *d) {
    if (d->func == METER_FUNC_COUNT) return;
    if (d->func != s->func) meterfmt_session_restart(s, d->func);
    if (s->hold || !d->valid) return;
    s->last = *d;
    s->have = true;
    s->ol = d->ol;
    s->raw_value = d->value;
    show(s);
    if (s->ol) return;
    if (!s->n || s->shown < s->min) s->min = s->shown;
    if (!s->n || s->shown > s->max) s->max = s->shown;
    s->sum += s->shown;
    s->n++;
}

void meterfmt_session_hold(struct meter_session *s, bool on) { s->hold = on; }

void meterfmt_session_autohold(struct meter_session *s, bool on) {
    s->autohold = on;
    s->held = s->ah_cand = false;
    if (on) s->hold = false;
}

void meterfmt_session_autohold_release(struct meter_session *s) { s->held = s->ah_cand = false; }

static double dabs(double v) { return v < 0 ? -v : v; }

static void count_in(struct meter_session *s) {
    if (!s->n || s->shown < s->min) s->min = s->shown;
    if (!s->n || s->shown > s->max) s->max = s->shown;
    s->sum += s->shown;
    s->n++;
}

bool meterfmt_session_feed_auto(struct meter_session *s, const struct meter_decoded *d, uint32_t now) {
    if (d->func == METER_FUNC_COUNT) return false;
    if (d->func != s->func) meterfmt_session_restart(s, d->func);
    if (s->hold || !d->valid) return false;
    if (!s->held) {  // the display follows the live reading, the statistics only what is held
        s->last = *d;
        s->have = true;
        s->ol = d->ol;
        s->raw_value = d->value;
        show(s);
    }
    if (d->ol) {
        s->ah_cand = false;
        return false;
    }
    double count = d->scale / pow10i(d->decimals);  // base units in one display count
    if (!s->ah_cand || dabs(d->value - s->ah_anchor) > METER_AH_STABLE_COUNTS * count) {
        s->ah_cand = true;
        s->ah_anchor = d->value;
        s->ah_since = now;
        return false;
    }
    if (now - s->ah_since < METER_AH_STABLE_MS || dabs(s->ah_anchor) <= METER_AH_ZERO_COUNTS * count) return false;
    if (s->held && dabs(s->ah_anchor - s->ah_held) <= METER_AH_BAND_COUNTS * count) return false;
    s->held = true;
    s->ah_held = s->ah_anchor;
    s->last = *d;
    s->have = true;
    s->ol = false;
    s->raw_value = d->value;
    show(s);
    count_in(s);
    return true;
}

bool meterfmt_session_rel(struct meter_session *s, bool on) {
    if (on && (!s->have || s->ol)) return false;
    s->rel = on;
    s->rel_ref = on ? s->raw_value : 0;
    if (s->have) show(s);
    meterfmt_session_clear_stats(s);  // the readings now mean something else
    return true;
}

double meterfmt_session_avg(const struct meter_session *s) { return s->n ? s->sum / s->n : __builtin_nan(""); }

void meterfmt_rangewatch_reset(struct meter_rangewatch *w) { w->have = false; w->skip = 0; }

bool meterfmt_rangewatch(struct meter_rangewatch *w, const struct meter_decoded *d) {
    bool changed = w->have && (d->range != w->range || (!d->ol && !w->ol && d->decimals != w->decimals));
    w->have = true;
    w->range = d->range;
    w->decimals = d->decimals;
    w->ol = d->ol;
    if (changed) w->skip = METER_JUMP_SKIP;
    if (!w->skip) return false;
    w->skip--;
    return true;
}

// --- trend -----------------------------------------------------------------------------------------------

uint32_t meterfmt_span_column_ms(unsigned span) {
    static const uint16_t ms[METER_SPANS] = {42, 250, 2500, 15000};
    return ms[span < METER_SPANS ? span : METER_SPAN_DEFAULT];
}

const char *meterfmt_span_name(unsigned span) {
    static const char *const names[METER_SPANS] = {"10s", "1min", "10min", "1h"};  // as every unit on screen: no space
    return names[span < METER_SPANS ? span : METER_SPAN_DEFAULT];
}

bool meterfmt_span_valid(const void *block) { return *(const uint8_t *)block < METER_SPANS; }

void meterfmt_trend_reset(struct meter_trend *t) {
    t->first = t->n = 0;
    t->started = t->onum = t->oov = t->ogap = false;
    t->seq++;
}

void meterfmt_trend_push(struct meter_trend *t, float lo, float hi) {
    unsigned i;
    if (t->first >= METER_TREND_N || t->n > METER_TREND_N) meterfmt_trend_reset(t);  // never index past it (it shares RAM)
    if (t->n < METER_TREND_N) {
        i = (t->first + t->n++) % METER_TREND_N;
    } else {
        i = t->first;  // overwrite the oldest
        t->first = (uint16_t)((t->first + 1) % METER_TREND_N);
    }
    t->lo[i] = lo;
    t->hi[i] = hi;
    t->seq++;
}

static void close_column(struct meter_trend *t) {
    if (t->onum) meterfmt_trend_push(t, t->olo, t->ohi);
    else if (t->oov) meterfmt_trend_push(t, __builtin_inff(), __builtin_inff());
    else if (t->ogap) meterfmt_trend_push(t, __builtin_nanf(""), __builtin_nanf(""));
    t->onum = t->oov = t->ogap = false;
}

void meterfmt_trend_step(struct meter_trend *t, uint32_t now, uint32_t col_ms, float v) {
    if (!t->started) {
        t->started = true;
        t->at = now;
    }
    if (now - t->at >= col_ms) {  // this sample belongs to the next column
        close_column(t);
        t->at += col_ms;
        if (now - t->at >= col_ms) t->at = now;  // fell behind (a hold, a flash write): no catching up
    }
    if (v != v) {
        t->ogap = true;
    } else if (v > 3e38f) {
        t->oov = true;
    } else {
        t->olo = !t->onum || v < t->olo ? v : t->olo;
        t->ohi = !t->onum || v > t->ohi ? v : t->ohi;
        t->onum = true;
    }
}
