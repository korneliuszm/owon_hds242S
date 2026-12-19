// ctrfilter.c: the read of the period counter to believe, among reads that flicker
#include <stdio.h>

#include <stddef.h>

#include "ctrfilter.h"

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

int main(void) {
    int16_t p[CTR_HIST], s[CTR_HIST];
    p[0] = 180; s[0] = 1500;
    CHECK(ctr_pick(p, s, 1, NULL) == 0, "one read is itself");
    // good, bad, good: the good group, the newer one
    p[1] = 31; s[1] = 1500; p[2] = 181; s[2] = 1500;
    CHECK(ctr_pick(p, s, 3, NULL) == 2, "good, bad, good: the newer good");
    // within 3 %: 180/1500 and 175/1500 agree (2.8 %), 170/1500 does not (5.6 %)
    p[1] = 175; s[1] = 1500; p[2] = 170; s[2] = 1500;
    CHECK(ctr_pick(p, s, 3, NULL) == 1, "175 agrees with 180, 170 stands alone: index 1");
    // two bad that differ from each other and from the good ones
    p[0] = 180; p[1] = 31; p[2] = 90; p[3] = 180; p[4] = 33;
    for (int i = 0; i < 5; i++) s[i] = 1500;
    CHECK(ctr_pick(p, s, 5, NULL) == 3, "five reads, two good: the good ones win over scattered bad");
    // a different span is the same ratio: 360 periods in 3000 samples agrees with 180 in 1500
    p[0] = 360; s[0] = 3000; p[1] = 180; s[1] = 1500;
    CHECK(ctr_pick(p, s, 2, NULL) == 1, "equal ratios agree");
    // no signal: zeros agree with each other, not with a count
    p[0] = 0; s[0] = 0; p[1] = 0; s[1] = 0; p[2] = 180; s[2] = 1500;
    CHECK(ctr_pick(p, s, 3, NULL) == 1, "two empty reads beat one count");
    p[0] = 0; s[0] = 1500; p[1] = 5; s[1] = 0;  // either half missing is empty
    CHECK(ctr_pick(p, s, 2, NULL) == 1, "empties agree");
    unsigned g;
    p[0] = 180; p[1] = 31; p[2] = 90; p[3] = 180; p[4] = 33;
    for (int i = 0; i < 5; i++) s[i] = 1500;
    CHECK(ctr_pick(p, s, 5, &g) == 3 && g == 2, "the group size: 2 of 5 (%u)", g);
    p[1] = 181; p[4] = 179;
    CHECK(ctr_pick(p, s, 5, &g) == 4 && g == 4, "4 of 5 agree (%u)", g);  // 90 stands alone
    CHECK(ctr_pick(p, s, 1, &g) == 0 && g == 1, "one read: a group of 1");
    // C4: periods x span past 21.5 M overflowed int32 (d * 100): 3300/7500 and 30/7500 are 110 times apart, not equal
    p[0] = 3300; s[0] = 7500; p[1] = 30; s[1] = 7500;
    CHECK(ctr_pick(p, s, 2, &g) == 1 && g == 1, "far-off reads at a long span do not agree (%u)", g);
    p[0] = 3300; p[1] = 3330; p[2] = 30;
    for (int i = 0; i < 3; i++) s[i] = 7500;
    CHECK(ctr_pick(p, s, 3, &g) == 1 && g == 2, "the two large reads agree, the small one stands alone (%u)", g);
    p[0] = 32767; s[0] = 32767; p[1] = 1; s[1] = 32767;  // the largest pair against the smallest
    CHECK(ctr_pick(p, s, 2, &g) == 1 && g == 1, "extremes do not agree (%u)", g);
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
