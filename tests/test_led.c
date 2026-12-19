// Host test of src/led.c: the Play/Pause light's patterns, sampled over time
#include <stdio.h>

#include "led.h"

static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

// Milliseconds green in [from, from + span)
static unsigned green_ms(const struct led_in *in, uint32_t from, uint32_t span) {
    unsigned n = 0;
    for (uint32_t t = from; t < from + span; t++) n += led_green(in, t);
    return n;
}

// Changes of colour in [from, from + span)
static unsigned edges(const struct led_in *in, uint32_t from, uint32_t span) {
    unsigned n = 0;
    for (uint32_t t = from + 1; t < from + span; t++) n += led_green(in, t) != led_green(in, t - 1);
    return n;
}

static void test_scope(void) {
    struct led_in in = {.screen = LED_SCOPE};
    CHECK(green_ms(&in, 1000, 5000) == 0);  // stopped: red
    in.running = true;
    CHECK(green_ms(&in, 1000, 5000) == 5000);  // acquiring: green
    in.waiting = true;
    CHECK(green_ms(&in, 1000, 5000) == 0);  // Normal, nothing triggering: red
    in.trig_ms = 3000;
    CHECK(green_ms(&in, 1000, 5000) == LED_TRIG_MS);  // one trigger: one flash
    in.single = true;
    CHECK(green_ms(&in, 10000, 10000) == 5000 && edges(&in, 10000, 10000) == 19);  // armed: 1 Hz, half green
}

static void test_meter(void) {
    struct led_in in = {.screen = LED_METER};
    CHECK(green_ms(&in, 1000, 5000) == 0);  // no reading yet: red
    in.reading_ms = 2000;
    CHECK(green_ms(&in, 1000, 5000) == LED_LIVE_MS);  // steady green while readings come, red after 2 s without
    for (uint32_t t = 2000; t < 6000; t += 400) in.reading_ms = t;  // readings every 400 ms: never a red gap
    CHECK(green_ms(&in, 6000, 1000) == 1000);
    in.hold = true;
    CHECK(green_ms(&in, 9900, LED_HOLD_MS) == 2 * LED_BLIP_MS && edges(&in, 9900, LED_HOLD_MS) == 4);  // double
    in.warn = true;  // the warning wins over Hold: 8 Hz, never the loader's 250 ms
    CHECK(green_ms(&in, 12000, 1200) == 600 && edges(&in, 12000, 1200) == 19);
    CHECK(LED_WARN_MS != 250U);
}

static void test_gen_battery(void) {
    struct led_in in = {.screen = LED_GEN};
    CHECK(green_ms(&in, 1000, 5000) == 0);
    in.gen_on = true;
    CHECK(green_ms(&in, 1000, 5000) == 5000);
    in.battery_low = true;  // three red flashes every 10 s over the green
    CHECK(green_ms(&in, 19500, LED_BATT_MS) == LED_BATT_MS - 300 && edges(&in, 19500, LED_BATT_MS) == 6);
    in.gen_on = false;  // and three green ones over red
    CHECK(green_ms(&in, 20000, LED_BATT_MS) == 300);
}

int main(void) {
    test_scope();
    test_meter();
    test_gen_battery();
    printf("led: %d checks, %s\n", checks, failures ? "FAILED" : "all passed");
    return failures != 0;
}
