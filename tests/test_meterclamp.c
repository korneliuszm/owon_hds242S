// meterclamp.c: the meter's session in amperes by a clamp's factor
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "meterclamp.h"

static int fails, checks;
#define CHECK(c, ...)                                     \
    do {                                                  \
        checks++;                                         \
        if (!(c)) {                                       \
            fails++;                                      \
            printf("FAIL line %d: ", __LINE__);           \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
        }                                                 \
    } while (0)

// COUNT of a range with DECIMALS in V (or mV), as the meter's session holds it
static struct meter_session session(double count, int decimals, bool mv) {
    struct meter_session s;
    memset(&s, 0, sizeof s);
    s.func = mv ? METER_DCMV : METER_DCV;
    s.have = true;
    s.last.unit = mv ? "mV" : "V";
    s.last.scale = mv ? 1e-3 : 1.0;
    s.last.decimals = (uint8_t)decimals;
    s.shown = s.raw_value = s.min = s.max = s.sum = count * s.last.scale / pow(10, decimals);
    s.n = 1;
    meterfmt_fixed(s.text, sizeof s.text, s.shown / s.last.scale, decimals);
    return s;
}

static void shows(double count, int decimals, bool mv, int32_t factor, const char *text, const char *unit) {
    struct meter_session s = session(count, decimals, mv);
    double v = s.shown;
    meterclamp_session(&s, factor);
    CHECK(!strcmp(s.text, text) && !strcmp(s.last.unit, unit), "%g at %d: %s %s, not %s %s", count, factor, s.text, s.last.unit, text, unit);
    double a = v * 1e5 / factor;
    CHECK(fabs(s.shown - a) <= fabs(a) * 1e-12 && s.min == s.shown && s.max == s.shown && s.sum == s.shown && s.raw_value == s.shown, "scaled");
}

int main(void) {
    // Only the four voltage functions: never a current one, nor AC Hz, whose reading is no voltage
    for (int f = 0; f <= METER_FUNC_COUNT; f++) {
        bool v = f == METER_DCV || f == METER_ACV || f == METER_DCMV || f == METER_ACMV;
        CHECK(meterclamp_takes((enum meter_func)f) == v, "function %d", f);
        if (meterclamp_takes((enum meter_func)f)) CHECK(!meterfmt_is_current((enum meter_func)f), "current %d", f);
    }

    shows(12345, 2, true, 1000, "12.345", "A");     // 123.45 mV at 10 mV/A
    shows(12345, 2, true, 100, "123.45", "A");      // at 1 mV/A
    shows(12345, 2, true, 10000, "1.2345", "A");    // at 100 mV/A
    shows(-12345, 2, true, 100000, "-123.45", "mA");  // at 1 V/A
    shows(15000, 4, false, 10000, "15.000", "A");   // 1.5000 V at 100 mV/A
    shows(15000, 4, false, 100000, "1.5000", "A");  // at 1 V/A: the 2 V range's last digit is 0.1 mA
    shows(6670, 2, true, 6670, "1.0000", "A");      // 66.70 mV at 66.7 mV/A
    shows(0, 2, true, 1000, "0.000", "A");
    shows(-1, 2, true, 1000000, "-0.001", "mA");    // 0.01 mV at 10 V/A: 1 uA
    shows(19999, 1, false, METERCLAMP_MIN, "19999000", "A");  // the largest: 1999.9 V at 0.1 mV/A
    shows(-19999, 1, false, METERCLAMP_MIN, "-19999000", "A");

    // The unit and decimals hang on range and factor only: no jump between small and large values
    for (int c = 0; c < 20000; c += 7) {
        struct meter_session s = session(c, 2, true);
        meterclamp_session(&s, 6670);
        CHECK(!strcmp(s.last.unit, "A") && s.last.decimals == 4, "count %d: %s %d", c, s.last.unit, s.last.decimals);
    }
    // Never coarser than the meter's own digit, at most one digit finer; the text always fits
    for (int32_t f = METERCLAMP_MIN; f <= METERCLAMP_MAX; f += f / 50 + 1) {
        for (int d = 0; d < 6; d++) {
            struct meter_session s = session(-19999, d > 1 ? d - 1 : d, d < 2);
            double digit = s.last.scale / pow(10, s.last.decimals) * 1e5 / f;
            meterclamp_session(&s, f);
            double step = s.last.scale / pow(10, s.last.decimals);
            CHECK((step <= digit * 1.01 || s.last.decimals >= 4) && (step > digit * 0.099 || step == 1.0) && strlen(s.text) <= 10,
                  "%d: a digit of %g shown to %g, %s", f, digit, step, s.text);
        }
    }

    // OL stays OL and no reading stays none, both in amperes; the reference and statistics follow
    struct meter_session s = session(0, 2, true);
    s.ol = true;
    strcpy(s.text, "OL");
    meterclamp_session(&s, 1000);
    CHECK(!strcmp(s.text, "OL") && !strcmp(s.last.unit, "A"), "OL");
    s = session(500, 2, true);
    s.rel = true, s.rel_ref = 0.1, s.min = -0.001, s.max = 0.002, s.sum = 0.004, s.n = 4;
    meterclamp_session(&s, 1000);
    CHECK(fabs(s.rel_ref - 10) < 1e-9 && fabs(s.min + 0.1) < 1e-9 && fabs(s.max - 0.2) < 1e-9, "reference, min, max");
    CHECK(fabs(meterfmt_session_avg(&s) - 0.1) < 1e-9 && s.n == 4, "average");

    char b[16];
    meterclamp_text(b, sizeof b, 10000);
    CHECK(!strcmp(b, "100mV/A"), "%s", b);
    meterclamp_text(b, sizeof b, 6670);
    CHECK(!strcmp(b, "66.7mV/A"), "%s", b);
    meterclamp_text(b, sizeof b, 75);
    CHECK(!strcmp(b, "0.75mV/A"), "%s", b);
    meterclamp_text(b, sizeof b, 123456);
    CHECK(!strcmp(b, "1234.56mV/A"), "%s", b);
    meterclamp_text(b, sizeof b, METERCLAMP_MAX);
    CHECK(!strcmp(b, "10000mV/A"), "%s", b);

    for (int p = 1; p < METERCLAMP_PRESETS; p++) CHECK(meterclamp_preset(meterclamp_preset_factor(p)) == p, "preset %d", p);
    CHECK(meterclamp_preset_factor(0) == 0 && meterclamp_preset_factor(-1) == 0 && meterclamp_preset_factor(9) == 0 && meterclamp_preset(6670) == 0, "custom");
    CHECK(meterclamp_preset(METERCLAMP_DEFAULT) == 2 && !meterclamp_valid(9) && meterclamp_valid(10) && !meterclamp_valid(1000001), "limits");
    printf("meterclamp: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
