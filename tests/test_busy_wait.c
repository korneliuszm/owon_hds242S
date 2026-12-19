// busy_wait.h: the wait of a save on a running erase starts at any time, even or odd, and ends after the limit.
#include <stdio.h>

#include "busy_wait.h"

static int failures, checks;

#define CHECK(cond, ...)                           \
    do {                                           \
        checks++;                                  \
        if (!(cond)) {                             \
            failures++;                            \
            printf("%s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                   \
            printf("\n");                          \
        }                                          \
    } while (0)

#define MAX 3000U

int main(void) {
    // C2: the first BUSY answer must keep waiting whatever the clock's parity (an even `now` failed at once)
    static const uint32_t starts[] = {0, 1, 2, 1000, 1001, 123456, 0xFFFFFFFEU, 0xFFFFFFFFU};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; i++) {
        uint32_t t0 = starts[i];
        struct busy_wait b = {0};
        CHECK(busy_wait_ok(&b, t0, MAX), "start %u: the first answer keeps waiting", (unsigned)t0);
        CHECK(busy_wait_ok(&b, t0 + 1, MAX), "start %u: still waiting after 1 ms", (unsigned)t0);
        CHECK(busy_wait_ok(&b, t0 + MAX - 1, MAX), "start %u: still waiting at the limit - 1", (unsigned)t0);
        CHECK(!busy_wait_ok(&b, t0 + MAX, MAX), "start %u: out of time at the limit", (unsigned)t0);
        CHECK(!busy_wait_ok(&b, t0 + MAX + 5000U, MAX), "start %u: and later", (unsigned)t0);
        busy_wait_end(&b);
        CHECK(busy_wait_ok(&b, t0 + MAX + 6000U, MAX), "start %u: a new wait starts again", (unsigned)t0);
    }
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
