// logcsv.c: the fixed scientific form against strtod over many values, the meter's and the waveforms' lines (one width
// each, every field read back as written), and the special values.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "logcsv.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static const char *sci(float v, unsigned d) {
    static char b[16];
    memset(b, 0, sizeof b);
    logcsv_sci(b, v, d);
    return b;
}

// The text of V read back is within half a unit of its last digit (and a float's rounding)
static void close_to(float v, unsigned d) {
    const char *s = sci(v, d);
    double got = strtod(s, NULL), want = (double)v, mag = want < 0 ? -want : want;
    double unit = 1;
    while (unit * 10 <= mag) unit *= 10;
    while (unit > mag && unit > 1e-37) unit /= 10;
    for (unsigned i = 1; i < d; i++) unit /= 10;
    double err = got - want;
    if (err < 0) err = -err;
    CHECK(strlen(s) == d + 6U);
    if (!(err <= unit * 0.5 + mag * 2e-7)) {
        printf("  %.9g -> %s (err %.3g, unit %.3g)\n", want, s, err, unit);
        fails++;
    }
}

int main(void) {
    CHECK(!strcmp(sci(1.0f, 6), "+1.00000E+00"));
    CHECK(!strcmp(sci(-0.0012345f, 5), "-1.2345E-03"));
    CHECK(!strcmp(sci(9.999996f, 6), "+1.00000E+01"));  // rounded up into the next decade
    CHECK(!strcmp(sci(0.0f, 6), "+0.00000E+00"));
    CHECK(!strcmp(sci(1e-40f, 5), "+0.0000E+00"));       // below 1e-38: zero
    CHECK(!strcmp(sci(LOGCSV_OL, 6), "+9.90000E+37"));
    CHECK(!strcmp(sci(LOGCSV_NONE, 6), "+9.91000E+37"));
    CHECK(!strcmp(sci(-LOGCSV_OL, 6), "-9.90000E+37"));
    float zero = 0.0f;
    CHECK(!strcmp(sci(zero / zero, 6), "+9.91000E+37") || !strcmp(sci(zero / zero, 6), "-9.91000E+37"));  // NaN
    CHECK(!strcmp(sci(1.0f / zero, 6), "+9.91000E+37"));
    CHECK(!strcmp(sci(3.4e38f, 6), "+3.40000E+38"));
    CHECK(!strcmp(sci(123456.7f, 7), "+1.234567E+05"));
    CHECK(!strcmp(sci(-2.5e-9f, 7), "-2.500000E-09"));
    unsigned seed = 1;
    for (int i = 0; i < 200000; i++) {
        seed = seed * 1103515245U + 12345U;
        unsigned r = seed >> 8;
        float m = (float)(r % 1000000U) / 100000.0f + 0.5f;
        int e = (int)(r / 1000000U % 60U) - 30;
        float v = m;
        for (; e > 0; e--) v *= 10.0f;
        for (; e < 0; e++) v /= 10.0f;
        if (r & 1U) v = -v;
        close_to(v, 5U + (unsigned)(i % 3));
    }

    // METER.CSV
    char line[LOGCSV_METER_LINE + 1];
    line[LOGCSV_METER_LINE] = 0;
    logcsv_meter_line(line, 123, METER_DCV, 1.5f);
    CHECK(!strcmp(line, "              12.3,+1.50000E+00,V,DC V\r\n"));
    logcsv_meter_line(line, 0x07FFFFFFU, METER_CONT, LOGCSV_OL);  // the longest time and name: no blank left
    CHECK(!strcmp(line, "13421772.7,+9.90000E+37,Ohm,Continuity\r\n"));
    logcsv_meter_line(line, 0, METER_ACMA, -0.0125f);
    CHECK(!strcmp(line, "              0.0,-1.25000E-02,A,AC mA\r\n"));
    CHECK(strtod(line, NULL) == 0.0);
    for (int f = 0; f <= METER_FUNC_COUNT; f++) {  // every function (and the unknown) fills the width exactly
        logcsv_meter_line(line, 0x07FFFFFFU, (enum meter_func)f, -1.0f);
        CHECK(strlen(line) == LOGCSV_METER_LINE && line[LOGCSV_METER_LINE - 2] == '\r' && line[0] != ',');
    }
    logcsv_meter_line(line, 0x07FFFFFFU, (enum meter_func)METER_LOG_CLAMP_DC, 12.345f);  // a current clamp's rows
    CHECK(!strcmp(line, "    13421772.7,+1.23450E+01,A,Clamp DC\r\n"));
    logcsv_meter_line(line, 5, (enum meter_func)METER_LOG_CLAMP_AC, LOGCSV_OL);
    CHECK(!strcmp(line, "           0.5,+9.90000E+37,A,Clamp AC\r\n"));
    char head[LOGCSV_METER_HEAD_MAX];
    CHECK(logcsv_meter_head(head, 0) == 30U && memcmp(head, "Time (s),Value,Unit,Function\r\n", 30) == 0);
    CHECK(logcsv_meter_head(head, 1796333645U) == 55U &&
          memcmp(head, "Time (s) from 2026-12-03 21:34:05,Value,Unit,Function\r\n", 55) == 0);

    // WAVnnnn.CSV
    char w[LOGCSV_WAVE_LINE_MAX + 1], h[LOGCSV_WAVE_HEAD_MAX + 1];
    CHECK(logcsv_wave_width(3) == 39U && logcsv_wave_width(1) == 27U && logcsv_wave_width(2) == 27U);
    CHECK(logcsv_wave_head(h, 3) == 26U && !memcmp(h, "Time (s),CH1 (V),CH2 (V)\r\n", 26));
    CHECK(logcsv_wave_head(h, 2) == 18U && !memcmp(h, "Time (s),CH2 (V)\r\n", 18));
    float volts[2] = {-1.25f, 0.004f};
    memset(w, 0, sizeof w);
    logcsv_wave_line(w, 3, -2.5e-6f, volts);
    CHECK(!strcmp(w, "-2.500000E-06,-1.2500E+00,+4.0000E-03\r\n"));
    memset(w, 0, sizeof w);
    logcsv_wave_line(w, 2, 0.001f, volts);
    CHECK(!strcmp(w, "+1.000000E-03,+4.0000E-03\r\n"));

    printf(fails ? "test_logcsv: %d failures\n" : "test_logcsv: all passed\n", fails);
    return fails ? 1 : 0;
}
