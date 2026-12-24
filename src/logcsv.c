#include "logcsv.h"

#include <string.h>

#include "clock.h"

static const float p10[39] = {1e0f,  1e1f,  1e2f,  1e3f,  1e4f,  1e5f,  1e6f,  1e7f,  1e8f,  1e9f,  1e10f, 1e11f, 1e12f,
                              1e13f, 1e14f, 1e15f, 1e16f, 1e17f, 1e18f, 1e19f, 1e20f, 1e21f, 1e22f, 1e23f, 1e24f, 1e25f,
                              1e26f, 1e27f, 1e28f, 1e29f, 1e30f, 1e31f, 1e32f, 1e33f, 1e34f, 1e35f, 1e36f, 1e37f, 1e38f};

void logcsv_sci(char *out, float v, unsigned digits) {
    if (digits < 2U) digits = 2U;
    if (digits > 7U) digits = 7U;  // a float's mantissa: the last digit stays right
    if (!(v - v == 0.0f)) v = LOGCSV_NONE;  // NaN or infinite
    *out++ = v < 0.0f ? '-' : '+';
    if (v < 0.0f) v = -v;
    int e = 0;
    uint32_t n = 0;
    if (v >= p10[0]) {
        while (e < 38 && v >= p10[e + 1]) e++;
        n = (uint32_t)(v / p10[e] * p10[digits - 1U] + 0.5f);
    } else if (v * p10[38] >= 1.0f) {  // below 1e-38: written as zero
        while (v * p10[-e] < 1.0f) e--;
        n = (uint32_t)(v * p10[-e] * p10[digits - 1U] + 0.5f);
    } else {
        e = 0;
    }
    if (n >= (uint32_t)p10[digits]) {  // 9.99999 rounded up
        n /= 10U;
        e++;
    }
    for (unsigned i = digits; i-- > 0;) {
        out[i + (i > 0)] = (char)('0' + n % 10U);
        n /= 10U;
    }
    out[1] = '.';
    out += digits + 1U;
    *out++ = 'E';
    *out++ = e < 0 ? '-' : '+';
    unsigned a = (unsigned)(e < 0 ? -e : e);
    *out++ = (char)('0' + a / 10U);
    *out = (char)('0' + a % 10U);
}

// Base unit and name of each function (meterfmt.h's order); the value is in the base unit
static const char *const units[METER_FUNC_COUNT] = {"V", "V", "V", "V", "Ohm", "Ohm", "V", "F", "A", "A", "A", "A", "Hz"};
static const char *const names[METER_FUNC_COUNT] = {"DC V", "AC V",  "DC mV", "AC mV", "Ohm",   "Continuity", "Diode",
                                                    "Cap",  "DC A",  "AC A",  "DC mA", "AC mA", "Freq"};

static size_t put(char *p, const char *s) {
    size_t n = strlen(s);
    memcpy(p, s, n);
    return n;
}

void logcsv_meter_line(char out[LOGCSV_METER_LINE], uint32_t tenths, enum meter_func f, float v) {
    char rest[LOGCSV_METER_LINE];
    size_t r = 0;
    rest[r++] = ',';
    logcsv_sci(rest + r, v, 6);
    r += 12;
    rest[r++] = ',';
    unsigned c = f;
    bool clamp = c == METER_LOG_CLAMP_DC || c == METER_LOG_CLAMP_AC;
    r += put(rest + r, clamp ? "A" : c < METER_FUNC_COUNT ? units[c] : "?");
    rest[r++] = ',';
    r += put(rest + r, clamp ? c == METER_LOG_CLAMP_DC ? "Clamp DC" : "Clamp AC" : c < METER_FUNC_COUNT ? names[c] : "?");
    // the time right-aligned in what is left: "s.t", blanks before
    size_t room = LOGCSV_METER_LINE - 2U - r, i = room;
    out[--i] = (char)('0' + tenths % 10U);
    out[--i] = '.';
    uint32_t s = tenths / 10U;
    do {
        out[--i] = (char)('0' + s % 10U);
        s /= 10U;
    } while (s && i > 0);
    memset(out, ' ', i);
    memcpy(out + room, rest, r);
    out[LOGCSV_METER_LINE - 2U] = '\r';
    out[LOGCSV_METER_LINE - 1U] = '\n';
}

unsigned logcsv_wave_width(unsigned chmask) {
    unsigned n = 13U + 2U;  // time, CRLF
    if (chmask & 1U) n += 12U;
    if (chmask & 2U) n += 12U;
    return n;
}

unsigned logcsv_meter_head(char *out, uint32_t start_local) {
    size_t n = put(out, "Time (s)");
    if (start_local) {
        n += put(out + n, " from ");
        clock_text(out + n, start_local);
        n += 19U;
    }
    n += put(out + n, ",Value,Unit,Function\r\n");
    return (unsigned)n;
}

unsigned logcsv_wave_head(char *out, unsigned chmask) {
    size_t n = put(out, "Time (s)");
    if (chmask & 1U) n += put(out + n, ",CH1 (V)");
    if (chmask & 2U) n += put(out + n, ",CH2 (V)");
    n += put(out + n, "\r\n");
    return (unsigned)n;
}

void logcsv_wave_line(char *out, unsigned chmask, float t, const float volts[2]) {
    logcsv_sci(out, t, 7);
    out += 13;
    for (unsigned c = 0; c < 2; c++) {
        if (!(chmask & (1U << c))) continue;
        *out++ = ',';
        logcsv_sci(out, volts[c], 5);
        out += 11;
    }
    out[0] = '\r';
    out[1] = '\n';
}
