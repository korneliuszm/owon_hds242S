// meteralarm.c: which reading trips it, how it ends, where it pauses, and when it beeps
#include <stdio.h>
#include <string.h>

#include "meteralarm.h"

static int fails, checks;
#define CHECK(c)                                                \
    do {                                                        \
        checks++;                                               \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static enum meteralarm_state st;
// The state after a reading of VALUE in quantity QTY, a digit being worth DIGIT
static enum meteralarm_state see(const struct meteralarm *c, int qty, float value, float digit) {
    struct meteralarm_in in = {.qty = (uint8_t)qty, .live = true, .value = value, .digit = digit};
    return st = meteralarm_judge(c, st, &in);
}

int main(void) {
    static const struct meteralarm zero;
    CHECK(meteralarm_valid(&zero) && zero.mode == METERALARM_OFF && see(&zero, METERALARM_V, 1e6f, 1) == METERALARM_IDLE);

    // Above 5 V on the 20 V range (1 mV a digit): 5.000 is inside, 5.001 not; it ends 5 digits back
    struct meteralarm c = {.high = 5000, .low = -1000, .mode = METERALARM_ABOVE};
    CHECK(see(&c, METERALARM_V, 5.0f, 1e-3f) == METERALARM_WATCH && see(&c, METERALARM_V, 5.001f, 1e-3f) == METERALARM_HIGH);
    CHECK(see(&c, METERALARM_V, 5.0f, 1e-3f) == METERALARM_HIGH && see(&c, METERALARM_V, 4.996f, 1e-3f) == METERALARM_HIGH);
    CHECK(see(&c, METERALARM_V, 4.995f, 1e-3f) == METERALARM_WATCH && see(&c, METERALARM_V, 4.999f, 1e-3f) == METERALARM_WATCH);
    CHECK(see(&c, METERALARM_V, -50.0f, 1e-3f) == METERALARM_WATCH);  // the low limit plays no part
    int changes = 0;  // noise of 2 digits around the limit: in alarm once, not on and off
    for (int i = 0; i < 100; i++) {
        enum meteralarm_state was = st;
        changes += see(&c, METERALARM_V, 5.0f + (float)(i % 5 - 2) * 1e-3f, 1e-3f) != was;
    }
    CHECK(changes == 1 && st == METERALARM_HIGH);

    // Below, with a negative limit in mV
    st = METERALARM_IDLE;
    c = (struct meteralarm){.high = 99999, .low = -1500, .mode = METERALARM_BELOW, .unit = 1};
    CHECK(see(&c, METERALARM_V, -0.0015f, 1e-5f) == METERALARM_WATCH && see(&c, METERALARM_V, -0.00151f, 1e-5f) == METERALARM_LOW);
    CHECK(see(&c, METERALARM_V, -0.00146f, 1e-5f) == METERALARM_LOW && see(&c, METERALARM_V, -0.00144f, 1e-5f) == METERALARM_WATCH);
    CHECK(see(&c, METERALARM_V, 1e3f, 0.1f) == METERALARM_WATCH);

    // Outside, the limits in either order; straight from one side to the other
    for (int swap = 0; swap < 2; swap++) {
        st = METERALARM_IDLE;
        c = (struct meteralarm){.high = swap ? 4750 : 5250, .low = swap ? 5250 : 4750, .mode = METERALARM_OUTSIDE};
        CHECK(see(&c, METERALARM_V, 5.0f, 1e-3f) == METERALARM_WATCH && see(&c, METERALARM_V, 5.251f, 1e-3f) == METERALARM_HIGH);
        CHECK(see(&c, METERALARM_V, 4.749f, 1e-3f) == METERALARM_LOW && see(&c, METERALARM_V, 4.753f, 1e-3f) == METERALARM_LOW);
        CHECK(see(&c, METERALARM_V, 4.756f, 1e-3f) == METERALARM_WATCH);
    }
    // A window of 4 digits, narrower than the hysteresis: still left again; one of none at all too
    c = (struct meteralarm){.high = 5002, .low = 4998, .mode = METERALARM_OUTSIDE};
    CHECK(see(&c, METERALARM_V, 5.004f, 1e-3f) == METERALARM_HIGH && see(&c, METERALARM_V, 5.0f, 1e-3f) == METERALARM_WATCH);
    c.high = c.low = 5000;
    CHECK(see(&c, METERALARM_V, 5.001f, 1e-3f) == METERALARM_HIGH && see(&c, METERALARM_V, 5.0f, 1e-3f) == METERALARM_WATCH);

    // Every unit watches its own quantity alone, at the right size
    static const struct { int qty; float one; } units[METERALARM_UNITS] = {
        {METERALARM_V, 1}, {METERALARM_V, 1e-3f}, {METERALARM_A, 1}, {METERALARM_A, 1e-3f}, {METERALARM_OHM, 1}, {METERALARM_OHM, 1e3f},
        {METERALARM_OHM, 1e6f}, {METERALARM_F, 1e-9f}, {METERALARM_F, 1e-6f}, {METERALARM_HZ, 1}, {METERALARM_HZ, 1e3f}, {METERALARM_LOOP, 1}};
    for (uint8_t u = 0; u < METERALARM_UNITS; u++) {
        c = (struct meteralarm){.high = 2500, .mode = METERALARM_ABOVE, .unit = u};
        CHECK(meteralarm_valid(&c) && (int)meteralarm_qty(&c) == units[u].qty);
        for (int q = 0; q <= METERALARM_NONE; q++) {
            st = METERALARM_IDLE;
            bool mine = q == units[u].qty;
            CHECK(see(&c, q, 2.51f * units[u].one, 0.01f * units[u].one) == (mine ? METERALARM_HIGH : METERALARM_PAUSED));
            CHECK(see(&c, q, 2.4f * units[u].one, 0.01f * units[u].one) == (mine ? METERALARM_WATCH : METERALARM_PAUSED));
        }
    }
    // The largest limit is told from the next reading up
    st = METERALARM_IDLE;
    c = (struct meteralarm){.high = METERALARM_MAX, .mode = METERALARM_ABOVE};
    CHECK(see(&c, METERALARM_V, 99999.0f, 1.0f) == METERALARM_WATCH && see(&c, METERALARM_V, 100001.0f, 1.0f) == METERALARM_HIGH);

    // No reading, a stale one, OL in ohms: no alarm, and it starts afresh; a held one pauses it
    struct meteralarm_in in = {.qty = METERALARM_V, .live = false, .value = 2e5f, .digit = 1.0f};
    CHECK(meteralarm_judge(&c, METERALARM_HIGH, &in) == METERALARM_WATCH);
    // Volts or amperes past the range are past every limit on their side
    static const struct { uint8_t mode; int8_t over; enum meteralarm_state want; } past[] = {
        {METERALARM_ABOVE, 1, METERALARM_HIGH}, {METERALARM_ABOVE, -1, METERALARM_WATCH}, {METERALARM_BELOW, 1, METERALARM_WATCH},
        {METERALARM_BELOW, -1, METERALARM_LOW}, {METERALARM_OUTSIDE, 1, METERALARM_HIGH}, {METERALARM_OUTSIDE, -1, METERALARM_LOW}};
    for (unsigned i = 0; i < sizeof past / sizeof past[0]; i++) {
        struct meteralarm a = {5000, -5000, past[i].mode, 0};
        struct meteralarm_in o = {.qty = METERALARM_V, .over = past[i].over, .digit = 1.0f};
        CHECK(meteralarm_judge(&a, METERALARM_WATCH, &o) == past[i].want);
        o.held = true;
        CHECK(meteralarm_judge(&a, METERALARM_HIGH, &o) == METERALARM_PAUSED);
    }
    in.live = in.held = true;
    CHECK(meteralarm_judge(&c, METERALARM_HIGH, &in) == METERALARM_PAUSED);

    CHECK(!meteralarm_valid(&(struct meteralarm){.high = METERALARM_MAX + 1}) && !meteralarm_valid(&(struct meteralarm){.low = -METERALARM_MAX - 1}));
    CHECK(!meteralarm_valid(&(struct meteralarm){.mode = METERALARM_MODES}) && !meteralarm_valid(&(struct meteralarm){.unit = METERALARM_UNITS}));
    for (int i = 0; i <= METERALARM_UNITS; i++) CHECK(!meteralarm_unit_names[i] == !meteralarm_scpi_units[i] && !meteralarm_unit_names[i] == (i == METERALARM_UNITS));

    // Beeps: at once on entering, then every 3 s, put off by another sound; an alarm coming and going at most once a second
    struct meteralarm_beep b = {0};
    CHECK(!meteralarm_beep(&b, METERALARM_WATCH, false, 100));
    CHECK(meteralarm_beep(&b, METERALARM_HIGH, false, 200) && !meteralarm_beep(&b, METERALARM_HIGH, false, 210));
    CHECK(!meteralarm_beep(&b, METERALARM_LOW, false, 3199) && meteralarm_beep(&b, METERALARM_LOW, false, 3200));
    CHECK(!meteralarm_beep(&b, METERALARM_HIGH, true, 6200) && meteralarm_beep(&b, METERALARM_HIGH, false, 6250));
    CHECK(!meteralarm_beep(&b, METERALARM_WATCH, false, 6300) && !meteralarm_beep(&b, METERALARM_HIGH, false, 6400));  // too soon
    CHECK(!meteralarm_beep(&b, METERALARM_HIGH, false, 7249) && meteralarm_beep(&b, METERALARM_HIGH, false, 7250));
    CHECK(!meteralarm_beep(&b, METERALARM_PAUSED, false, 20000) && !meteralarm_beep(&b, METERALARM_IDLE, false, 30000));
    CHECK(meteralarm_beep(&b, METERALARM_LOW, false, 30001));
    b = (struct meteralarm_beep){0};  // over the clock's wrap
    CHECK(meteralarm_beep(&b, METERALARM_HIGH, false, 0xFFFFFF00U) && !meteralarm_beep(&b, METERALARM_HIGH, false, 0x100U) &&
          meteralarm_beep(&b, METERALARM_HIGH, false, 0xFFFFFF00U + METERALARM_REPEAT_MS));
    printf("meteralarm: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
