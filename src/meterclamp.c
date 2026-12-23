#include "meterclamp.h"

#include <string.h>

const char *const meterclamp_preset_names[] = {"Custom", "1mV/A", "10mV/A", "100mV/A", 0};
static const int32_t factors[METERCLAMP_PRESETS] = {0, 100, 1000, 10000};

bool meterclamp_takes(enum meter_func f) { return f == METER_DCV || f == METER_ACV || f == METER_DCMV || f == METER_ACMV; }

double meterclamp_per_volt(int32_t factor) { return 1e5 / factor; }

int meterclamp_preset(int32_t factor) {
    for (int i = 1; i < METERCLAMP_PRESETS; i++) {
        if (factors[i] == factor) return i;
    }
    return 0;
}

int32_t meterclamp_preset_factor(int p) { return p > 0 && p < METERCLAMP_PRESETS ? factors[p] : 0; }

void meterclamp_session(struct meter_session *s, int32_t factor) {
    double k = meterclamp_per_volt(factor);
    s->shown *= k;
    s->raw_value *= k;
    s->rel_ref *= k;
    s->min *= k;
    s->max *= k;
    s->sum *= k;
    // A digit's worth, then the decimals that show it whole: at most one digit finer than the meter reads
    float digit = (float)(s->last.scale * k), step = 1.0f;
    for (int i = 0; i < s->last.decimals; i++) digit /= 10.0f;
    int n = 0;
    while (n < 7 && step > digit * 1.001f) {
        step /= 10.0f;
        n++;
    }
    bool milli = n > 4;
    s->last.unit = milli ? "mA" : "A";
    s->last.scale = milli ? 1e-3 : 1.0;
    s->last.decimals = (uint8_t)(milli ? n - 3 : n);
    if (s->have && !s->ol) meterfmt_fixed(s->text, sizeof s->text, s->shown / s->last.scale, s->last.decimals);
}

void meterclamp_text(char *out, int cap, int32_t factor) {
    meterfmt_fixed(out, cap, factor / 100.0, factor % 100 == 0 ? 0 : factor % 10 == 0 ? 1 : 2);
    int n = (int)strlen(out);
    for (const char *u = "mV/A"; *u && n + 1 < cap; u++) out[n++] = *u;
    out[n] = 0;
}
