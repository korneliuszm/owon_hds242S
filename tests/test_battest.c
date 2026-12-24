// battest.c: the battery test's states, their edges, and what a contact being made shows
#include <stdio.h>
#include <string.h>

#include "battest.h"

static int fails, checks;
#define CHECK(c)                                                \
    do {                                                        \
        checks++;                                               \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static struct battest b;
static int settled(float v) {  // a fresh cell of V
    battest_reset(&b);
    for (int i = 0; i < 3; i++) battest_feed(&b, v, false);
    return battest_state(&b);
}
static int next(float v) {  // the leads on something else, without a reset
    for (int i = 0; i < 3; i++) battest_feed(&b, v, false);
    return battest_state(&b);
}

int main(void) {
    static const struct {
        float v;
        int s;
        const char *kind;
    } cells[] = {
        {0.0f, BATTEST_WAIT, ""},
        {-0.15f, BATTEST_WAIT, ""},
        {0.5f, BATTEST_FLAT, "AA / AAA"},
        {1.0f, BATTEST_FLAT, "AA / AAA"},
        {1.2f, BATTEST_LOW, "AA / AAA"},
        {1.3f, BATTEST_LOW, "AA / AAA"},
        {1.4f, BATTEST_GOOD, "AA / AAA"},
        {1.8f, BATTEST_GOOD, "AA / AAA"},
        {2.2f, BATTEST_UNSURE, ""},
        {3.0f, BATTEST_FLAT, "Li-ion 18650"},
        {3.6f, BATTEST_LOW, "Li-ion 18650"},
        {3.7f, BATTEST_GOOD, "Li-ion 18650"},
        {4.2f, BATTEST_GOOD, "Li-ion 18650"},
        {5.1f, BATTEST_UNSURE, ""},
        {6.4f, BATTEST_FLAT, "Li-ion pack 2S"},
        {8.4f, BATTEST_GOOD, "Li-ion pack 2S"},
        {9.3f, BATTEST_UNSURE, "9V block, or empty 3S pack"},
        {10.8f, BATTEST_LOW, "Li-ion pack 3S"},
        {12.6f, BATTEST_GOOD, "Li-ion pack 3S"},
        {14.3f, BATTEST_LOW, "Li-ion pack 4S"},
        {16.8f, BATTEST_GOOD, "Li-ion pack 4S"},
        {21.0f, BATTEST_LOW, "Li-ion pack 6S"},
        {25.2f, BATTEST_GOOD, "Li-ion pack 6S"},
        {48.0f, BATTEST_HIGH, ""},
        {-1.5f, BATTEST_REVERSED, ""},
        {-12.0f, BATTEST_REVERSED, ""},
    };
    for (unsigned i = 0; i < sizeof cells / sizeof cells[0]; i++) {
        CHECK(settled(cells[i].v) == cells[i].s && !strcmp(battest_kind(&b), cells[i].kind));
    }
    CHECK(settled(1.523f) == BATTEST_GOOD && b.mv == 1523);
    CHECK(settled(-1.523f) == BATTEST_REVERSED && b.mv == -1523);

    // A contact being made: one reading on the way up shows nothing, nor do two that differ
    battest_reset(&b);
    battest_feed(&b, 0.0f, false);
    battest_feed(&b, 0.4f, false);
    CHECK(battest_state(&b) == BATTEST_WAIT);
    battest_feed(&b, 0.9f, false);
    CHECK(battest_state(&b) == BATTEST_WAIT);
    battest_feed(&b, 1.52f, false);
    CHECK(battest_state(&b) == BATTEST_WAIT);
    battest_feed(&b, 1.521f, false);
    CHECK(battest_state(&b) == BATTEST_GOOD && b.mv == 1521);
    battest_feed(&b, 0.7f, false);  // the leads lifted: the sad face doesn't flash by
    CHECK(battest_state(&b) == BATTEST_GOOD && b.mv == 1521);
    battest_feed(&b, 0.01f, false);
    battest_feed(&b, -0.01f, false);
    CHECK(battest_state(&b) == BATTEST_WAIT && b.mv == 0);

    // At an edge the state stays until HYST past it, either way
    CHECK(settled(1.355f) == BATTEST_GOOD && next(1.345f) == BATTEST_GOOD && next(1.335f) == BATTEST_LOW && next(1.355f) == BATTEST_LOW &&
          next(1.365f) == BATTEST_GOOD);
    CHECK(settled(1.095f) == BATTEST_FLAT && next(1.105f) == BATTEST_FLAT && next(1.112f) == BATTEST_LOW && next(1.095f) == BATTEST_LOW && next(1.085f) == BATTEST_FLAT);

    // Straight from one cell to another
    CHECK(settled(1.55f) == BATTEST_GOOD && next(1.0f) == BATTEST_FLAT && next(1.25f) == BATTEST_LOW && next(-1.25f) == BATTEST_REVERSED);

    battest_reset(&b);
    battest_feed(&b, 0, true);
    battest_feed(&b, 0, true);
    CHECK(battest_state(&b) == BATTEST_HIGH);

    static const struct {
        float v;
        int percent;
    } bars[] = {{0.5f, 5}, {1.2f, 50}, {1.5f, 100}, {1.8f, 100}, {3.0f, 5}, {3.75f, 50}, {4.2f, 100}, {11.25f, 50}, {25.2f, 100}, {-1.5f, 5}};
    for (unsigned i = 0; i < sizeof bars / sizeof bars[0]; i++) CHECK(settled(bars[i].v) >= 0 && battest_percent(&b) == bars[i].percent);
    // A pack's readings may move more, by its cells; its limits are as many times as wide
    CHECK(settled(11.15f) == BATTEST_GOOD && next(11.08f) == BATTEST_GOOD && next(11.06f) == BATTEST_LOW && next(11.12f) == BATTEST_LOW);
    printf("battest: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
