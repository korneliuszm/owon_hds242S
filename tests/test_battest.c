// battest.c: the battery test's states, their edges, and what a contact being made shows
#include <stdio.h>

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
    return b.state;
}
static int next(float v) {  // the leads on something else, without a reset
    for (int i = 0; i < 3; i++) battest_feed(&b, v, false);
    return b.state;
}

int main(void) {
    static const struct {
        float v;
        int s;
    } cells[] = {
        {0.0f, BATTEST_WAIT},   {0.05f, BATTEST_WAIT},  {-0.15f, BATTEST_WAIT}, {0.5f, BATTEST_FLAT},      {1.0f, BATTEST_FLAT},
        {1.2f, BATTEST_LOW},    {1.3f, BATTEST_LOW},    {1.4f, BATTEST_GOOD},   {1.6f, BATTEST_GOOD},      {1.8f, BATTEST_GOOD},
        {2.0f, BATTEST_HIGH},   {3.1f, BATTEST_HIGH},   {9.0f, BATTEST_HIGH},   {-1.5f, BATTEST_REVERSED}, {-9.0f, BATTEST_REVERSED},
    };
    for (unsigned i = 0; i < sizeof cells / sizeof cells[0]; i++) CHECK(settled(cells[i].v) == cells[i].s);
    CHECK(settled(1.523f) == BATTEST_GOOD && b.mv == 1523);
    CHECK(settled(-1.523f) == BATTEST_REVERSED && b.mv == -1523);

    // A contact being made: one reading on the way up shows nothing, nor do two that differ
    battest_reset(&b);
    battest_feed(&b, 0.0f, false);
    battest_feed(&b, 0.4f, false);
    CHECK(b.state == BATTEST_WAIT);
    battest_feed(&b, 0.9f, false);
    CHECK(b.state == BATTEST_WAIT);
    battest_feed(&b, 1.52f, false);
    CHECK(b.state == BATTEST_WAIT);
    battest_feed(&b, 1.521f, false);
    CHECK(b.state == BATTEST_GOOD && b.mv == 1521);
    battest_feed(&b, 0.7f, false);  // the leads lifted: the sad face doesn't flash by
    CHECK(b.state == BATTEST_GOOD && b.mv == 1521);
    battest_feed(&b, 0.01f, false);
    battest_feed(&b, -0.01f, false);
    CHECK(b.state == BATTEST_WAIT && b.mv == 0);

    // At an edge the state stays until HYST past it, either way
    CHECK(settled(1.355f) == BATTEST_GOOD && next(1.345f) == BATTEST_GOOD && next(1.335f) == BATTEST_LOW && next(1.355f) == BATTEST_LOW &&
          next(1.365f) == BATTEST_GOOD);
    CHECK(settled(1.095f) == BATTEST_FLAT && next(1.105f) == BATTEST_FLAT && next(1.112f) == BATTEST_LOW && next(1.095f) == BATTEST_LOW && next(1.085f) == BATTEST_FLAT);

    // Straight from one cell to another
    CHECK(settled(1.55f) == BATTEST_GOOD && next(1.0f) == BATTEST_FLAT && next(1.25f) == BATTEST_LOW && next(-1.25f) == BATTEST_REVERSED);

    battest_reset(&b);
    battest_feed(&b, 0, true);
    battest_feed(&b, 0, true);
    CHECK(b.state == BATTEST_HIGH);

    CHECK(battest_percent(0) == 5 && battest_percent(-1500) == 5 && battest_percent(1000) == 15 && battest_percent(1200) == 50 &&
          battest_percent(1500) == 100 && battest_percent(1800) == 100);
    printf("battest: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
