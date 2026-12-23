// meterloop.c against OpenOSC's docs/DMM_CURRENT_LOOP.md examples and its current_loop.cpp classification
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "meterloop.h"
#include "ui/fonts.h"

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

static struct meterloop_out eval(const struct meterloop *c, float ma) {
    struct meterloop_out o;
    meterloop_eval(c, ma, &o);
    return o;
}

static const char *text(const struct meterloop *c, float ma) {
    static char b[48];
    struct meterloop_out o = eval(c, ma);
    meterloop_text(b, sizeof b, c, &o, "12.000mA");
    return b;
}

int main(void) {
    struct meterloop c = METERLOOP_DEFAULT;
    CHECK(meterloop_valid(&c) && meterloop_preset(&c) == 1, "the default is the 0..100%% preset");
    // the doc's linear examples: 4 mA 0 %, 12 mA 50 %, 20 mA 100 %, 3.5 mA -3.1 %, 21 mA 106.3 %
    CHECK(fabsf(eval(&c, 12.0f).percent - 50.0f) < 1e-4f && eval(&c, 12.0f).state == METERLOOP_IN, "12 mA");
    CHECK(eval(&c, 4.0f).state == METERLOOP_IN && eval(&c, 20.0f).state == METERLOOP_IN, "the span's ends are in it");
    CHECK(strcmp(text(&c, 3.5f), "-3.1% LOW") == 0, "3.5 mA: %s", text(&c, 3.5f));
    CHECK(strcmp(text(&c, 21.0f), "106.3% HIGH") == 0, "21 mA: %s", text(&c, 21.0f));
    CHECK(strcmp(text(&c, 12.0f), "50.0%") == 0, "the percentage once on the default span: %s", text(&c, 12.0f));
    CHECK(strcmp(text(&c, 0.5f), "OPEN") == 0 && strcmp(text(&c, -0.5f), "OPEN") == 0, "under 1 mA either way: OPEN");
    CHECK(eval(&c, -1.0f).state == METERLOOP_LOW && eval(&c, 1.0f).state == METERLOOP_LOW, "reverse current, 1 mA: LOW");
    CHECK(strcmp(text(&c, 4.0004f), "0.0%") == 0, "no -0.0 or tiny: %s", text(&c, 4.0004f));
    CHECK(strcmp(text(&c, 3.9996f), "0.0% LOW") == 0, "no -0.0: %s", text(&c, 3.9996f));

    // NAMUR NE43: FAULT LO to 3.6 mA, LOW above it, HIGH under 21 mA, FAULT HI from 21 mA; reverse current stays LOW
    c.flags |= METERLOOP_F_NAMUR;
    CHECK(eval(&c, 3.6f).state == METERLOOP_FAULT_LO && eval(&c, 1.0f).state == METERLOOP_FAULT_LO, "NE43 low band");
    CHECK(eval(&c, 3.7f).state == METERLOOP_LOW && eval(&c, 20.5f).state == METERLOOP_HIGH, "NE43 between");
    CHECK(strcmp(text(&c, 21.0f), "106.3% FAULT HI") == 0, "21 mA with NE43: %s", text(&c, 21.0f));
    CHECK(eval(&c, -2.0f).state == METERLOOP_LOW && eval(&c, 0.2f).state == METERLOOP_OPEN, "NE43: reverse, open");

    // 0-20 mA: 0 mA is 0 %, no OPEN or NE43
    c.flags = METERLOOP_F_ZERO | METERLOOP_F_NAMUR;
    CHECK(eval(&c, 0.0f).state == METERLOOP_IN && fabsf(eval(&c, 10.0f).percent - 50.0f) < 1e-4f, "0-20 mA");
    CHECK(eval(&c, 21.5f).state == METERLOOP_HIGH && eval(&c, -0.5f).state == METERLOOP_LOW, "0-20 mA ignores NE43");

    // the 32..212 °F preset: 12 mA is 122.0 °F, 50.0 %; Scaled puts the mA in the text instead
    c = (struct meterloop)METERLOOP_DEFAULT;
    meterloop_set_preset(&c, 5);
    CHECK(c.low == 320 && c.high == 2120 && c.unit == 2 && meterloop_preset(&c) == 5, "the F preset");
    CHECK(strcmp(text(&c, 12.0f), "122.0" UI_DEGREE "F 50.0%") == 0, "122.0 F: %s", text(&c, 12.0f));
    c.flags |= METERLOOP_F_SCALED;
    CHECK(strcmp(text(&c, 12.0f), "12.000mA 50.0%") == 0, "scaled: %s", text(&c, 12.0f));
    char v[16];
    struct meterloop_out o = eval(&c, 12.0f);
    meterloop_value(v, sizeof v, &c, &o);
    CHECK(strcmp(v, "122.0") == 0, "the digits: %s", v);
    c.low = 321;
    CHECK(meterloop_preset(&c) == 0, "changed ends: Custom");

    // square root: 8 mA on 4-20 mA is 50 % of flow; below the span held at 0
    c = (struct meterloop)METERLOOP_DEFAULT;
    c.flags = METERLOOP_F_SQRT;
    CHECK(fabsf(eval(&c, 8.0f).percent - 50.0f) < 1e-3f, "sqrt 8 mA: %f", (double)eval(&c, 8.0f).percent);
    CHECK(eval(&c, 3.0f).percent == 0.0f && fabsf(eval(&c, 22.0f).percent - 100.0f) < 1e-4f, "sqrt held at 0..100");

    // whole units round the ends half away from zero, and the value shows no decimal
    c = (struct meterloop)METERLOOP_DEFAULT;
    c.low = -15;
    c.high = 1234;
    meterloop_set_whole(&c, true);
    CHECK(c.low == -20 && c.high == 1230, "rounded ends %ld %ld", (long)c.low, (long)c.high);
    CHECK(meterloop_align(&c, 2000000) == METERLOOP_MAX && meterloop_align(&c, -999995) == -1000000, "clamped");
    meterloop_set_preset(&c, 10);  // 0..1000 A, whole units
    o = eval(&c, 12.0f);
    meterloop_value(v, sizeof v, &c, &o);
    CHECK(strcmp(v, "500") == 0 && strcmp(text(&c, 12.0f), "500A 50.0%") == 0, "whole: %s, %s", v, text(&c, 12.0f));

    // an inverse loop: low above high
    c = (struct meterloop)METERLOOP_DEFAULT;
    c.low = 1000;
    c.high = 0;
    c.unit = 4;  // psi
    CHECK(strcmp(text(&c, 8.0f), "75.0psi 25.0%") == 0, "inverse: %s", text(&c, 8.0f));

    CHECK(!meterloop_valid(&(struct meterloop){0, 1000, METERLOOP_UNITS, 0}), "unknown unit");
    CHECK(!meterloop_valid(&(struct meterloop){0, 1000, 0, 0x20}), "unknown flag");
    CHECK(!meterloop_valid(&(struct meterloop){METERLOOP_MIN - 1, 1000, 0, 0}), "end out of range");
    printf("%d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
