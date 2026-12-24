#include "meterloop.h"

#include <string.h>

#include "meterfmt.h"
#include "ui/fonts.h"

#define OPEN_MA 1.0f  // OpenOSC's: OPEN under 1 mA either way; NE43's bands from 3.6 mA and 21 mA
#define FAULT_LO_MA 3.6f
#define FAULT_HI_MA 21.0f
#define EPS_MA 1e-4f  // 4.000 and 20.000 mA are in span despite rounding (a tenth of the meter's last digit)

const char *const meterloop_unit_names[] = {"Auto", "%", UI_DEGREE "F", UI_DEGREE "C", "psi", "bar", "Pa", "kPa", "\"WC",
                                            "CFM", "GPM", "ppm", "%RH", "Hz", "A", "kW", 0};
const char *const meterloop_scpi_units[] = {"Auto", "%", "\xC2\xB0" "F", "\xC2\xB0" "C", "psi", "bar", "Pa", "kPa", "\"WC",
                                            "CFM", "GPM", "ppm", "%RH", "Hz", "A", "kW", 0};
const char *const meterloop_preset_names[] = {"Custom", "0..100%", "0..60Hz", "0..2000ppm", "0..100%RH",
                                              "32..212" UI_DEGREE "F", "-40..100" UI_DEGREE "C", "0..5\"WC", "0..100psi",
                                              "0..16bar", "0..1000A", "0..500kW", 0};
const char *const meterloop_scpi_presets[] = {"Custom", "0..100%", "0..60 Hz", "0..2000 ppm", "0..100%RH",
                                              "32..212 \xC2\xB0" "F", "-40..100 \xC2\xB0" "C", "0..5 \"WC", "0..100 psi",
                                              "0..16 bar", "0..1000 A", "0..500 kW", 0};

// OpenOSC's LoopPresets: low, high (tenths), unit, whole units
static const struct {
    int32_t low, high;
    uint8_t unit;
    bool whole;
} presets[METERLOOP_PRESETS - 1] = {
    {0, 1000, 0, false},  {0, 600, 13, false},   {0, 20000, 11, true}, {0, 1000, 12, false},
    {320, 2120, 2, false}, {-400, 1000, 3, false}, {0, 50, 8, false},    {0, 1000, 4, false},
    {0, 160, 5, false},    {0, 10000, 14, true},   {0, 5000, 15, true},
};

bool meterloop_valid(const struct meterloop *c) {
    return c->low >= METERLOOP_MIN && c->low <= METERLOOP_MAX && c->high >= METERLOOP_MIN && c->high <= METERLOOP_MAX &&
           c->unit < METERLOOP_UNITS && !(c->flags & ~METERLOOP_F_ALL);
}

static float sqrt_f(float x) {  // Newton: no libm in the firmware
    if (!(x > 0.0f)) return 0.0f;
    float r = x > 1.0f ? x : 1.0f;
    for (int i = 0; i < 24; i++) r = 0.5f * (r + x / r);
    return r;
}

void meterloop_eval(const struct meterloop *c, float ma, struct meterloop_out *o) {
    bool zero = c->flags & METERLOOP_F_ZERO;
    float bottom = zero ? 0.0f : 4.0f, f = (ma - bottom) / (20.0f - bottom);
    if (c->flags & METERLOOP_F_SQRT) f = sqrt_f(f > 1.0f ? 1.0f : f);  // the flow's: held at 0..100 %
    o->percent = f * 100.0f;
    o->value = (float)c->low / 10.0f + f * (float)(c->high - c->low) / 10.0f;
    float a = ma < 0 ? -ma : ma;
    o->state = METERLOOP_IN;
    if (!zero && a < OPEN_MA - EPS_MA) o->state = METERLOOP_OPEN;
    else if (!zero && ma < 0) o->state = METERLOOP_LOW;  // reverse current is measurable, NE43 or not
    else if (!zero && (c->flags & METERLOOP_F_NAMUR) && ma <= FAULT_LO_MA + EPS_MA) o->state = METERLOOP_FAULT_LO;
    else if (!zero && (c->flags & METERLOOP_F_NAMUR) && ma >= FAULT_HI_MA - EPS_MA) o->state = METERLOOP_FAULT_HI;
    else if (ma < bottom - EPS_MA) o->state = METERLOOP_LOW;
    else if (ma > 20.0f + EPS_MA) o->state = METERLOOP_HIGH;
}

int32_t meterloop_align(const struct meterloop *c, int32_t t) {
    t = t < METERLOOP_MIN ? METERLOOP_MIN : t > METERLOOP_MAX ? METERLOOP_MAX : t;
    if (c->flags & METERLOOP_F_WHOLE) t = (t >= 0 ? t + 5 : t - 5) / 10 * 10;  // half away from zero; stays within
    return t;
}

void meterloop_set_whole(struct meterloop *c, bool on) {
    c->flags = (uint8_t)(on ? c->flags | METERLOOP_F_WHOLE : c->flags & ~METERLOOP_F_WHOLE);
    c->low = meterloop_align(c, c->low);
    c->high = meterloop_align(c, c->high);
}

int meterloop_preset(const struct meterloop *c) {
    for (int i = 0; i < METERLOOP_PRESETS - 1; i++) {
        if (presets[i].low == c->low && presets[i].high == c->high && presets[i].unit == c->unit &&
            presets[i].whole == !!(c->flags & METERLOOP_F_WHOLE))
            return i + 1;
    }
    return 0;
}

void meterloop_set_preset(struct meterloop *c, int p) {
    if (p < 1 || p >= METERLOOP_PRESETS) return;
    c->low = presets[p - 1].low;
    c->high = presets[p - 1].high;
    c->unit = presets[p - 1].unit;
    c->flags = (uint8_t)(presets[p - 1].whole ? c->flags | METERLOOP_F_WHOLE : c->flags & ~METERLOOP_F_WHOLE);
}

const char *meterloop_tag(const struct meterloop_out *o) {
    static const char *const tags[] = {"", "OPEN", "LOW", "HIGH", "FAULT LO", "FAULT HI"};
    return tags[o->state];
}

const char *meterloop_unit(const struct meterloop *c) {
    if (c->unit) return meterloop_unit_names[c->unit];
    return c->low == 0 && c->high == 1000 ? "%" : "";  // Auto: % on the default span only
}

static void fixed(char *out, int cap, float v, int decimals) {  // what rounds to zero shows as zero, never "-0.0"
    float a = v < 0 ? -v : v;
    meterfmt_fixed(out, cap, a < (decimals ? 0.05f : 0.5f) ? 0.0 : (double)v, decimals);
}

static void append(char *out, int cap, const char *s) {
    int n = (int)strlen(out);
    while (*s && n + 1 < cap) out[n++] = *s++;
    out[n] = 0;
}

void meterloop_value(char *out, int cap, const struct meterloop *c, const struct meterloop_out *o) {
    fixed(out, cap, o->value, c->flags & METERLOOP_F_WHOLE ? 0 : 1);
}

void meterloop_text(char *out, int cap, const struct meterloop *c, const struct meterloop_out *o, const char *ma) {
    out[0] = 0;
    if (o->state != METERLOOP_OPEN) {
        const char *u = meterloop_unit(c);
        bool percent = u[0] == '%' && !u[1];  // the value is the percentage: shown once
        if (c->flags & METERLOOP_F_SCALED) {
            append(out, cap, ma);
        } else if (!percent) {
            meterloop_value(out, cap, c, o);
            append(out, cap, u);
        }
        if (!(percent && (c->flags & METERLOOP_F_SCALED))) {  // else the digits show it
            char p[16];
            fixed(p, sizeof p, o->percent, 1);
            if (out[0]) append(out, cap, " ");
            append(out, cap, p);
            append(out, cap, "%");
        }
    }
    if (o->state != METERLOOP_IN) {
        if (out[0]) append(out, cap, " ");
        append(out, cap, meterloop_tag(o));
    }
}
