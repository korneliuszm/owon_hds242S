// keyev.c: press, hold, repeat and release from a polled key number, a missed scan, a key change, and injection.
#include <stdio.h>
#include <string.h>

#include "keyev.h"
#include "keys.h"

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

static keyev_t k;
static keyev_event_t log_[64];
static int nlog;
static uint32_t t;

// Polls every 20 ms (the scan rate) from the current time for MS, with KEY (0: idle); records every event
static void run(int key, uint32_t ms) {
    for (uint32_t end = t + ms; t < end; t += 20) {
        keyev_event_t ev;
        while (keyev_poll(&k, key, t, &ev)) {
            if (nlog < 64) log_[nlog++] = ev;
        }
    }
}

static int count(enum keyev_type type) {
    int n = 0;
    for (int i = 0; i < nlog; i++) n += log_[i].type == type;
    return n;
}

static void reset(void) {
    keyev_init(&k);
    nlog = 0;
    t = 1000;
}

static void test_tap(void) {
    reset();
    run(0, 100);
    CHECK(nlog == 0, "nothing without a key");
    run(KEY_F1, 200);
    CHECK(nlog == 1 && log_[0].type == KEYEV_PRESS && log_[0].key == KEY_F1 && !log_[0].injected, "press at once");
    run(0, 100);
    CHECK(nlog == 2 && log_[1].type == KEYEV_RELEASE && log_[1].key == KEY_F1, "then the release");
    CHECK(log_[1].held_ms >= 200 && log_[1].held_ms < 260, "held %lu ms", (unsigned long)log_[1].held_ms);
    CHECK(count(KEYEV_HOLD) == 0 && count(KEYEV_REPEAT) == 0, "a tap has no hold or repeat");
}

static void test_hold(void) {
    reset();
    run(KEY_F2, 980);
    CHECK(count(KEYEV_HOLD) == 0, "no hold before 1 s");
    run(KEY_F2, 40);
    CHECK(count(KEYEV_HOLD) == 1 && log_[1].key == KEY_F2, "one hold at 1 s");
    run(KEY_F2, 3000);
    CHECK(count(KEYEV_HOLD) == 1 && count(KEYEV_REPEAT) == 0, "held longer: still one, and no repeat of a non-arrow");
    run(0, 100);
    CHECK(count(KEYEV_RELEASE) == 1, "released");
}

static void test_repeat(void) {
    reset();
    run(KEY_RIGHT, 380);
    CHECK(count(KEYEV_REPEAT) == 0, "no repeat before 0.4 s");
    run(KEY_RIGHT, 40);
    CHECK(count(KEYEV_REPEAT) == 1 && log_[1].n == 1, "first repeat at 0.4 s");
    run(KEY_RIGHT, 580);  // to 1000 ms: repeats at 400, 480, ... 960
    CHECK(count(KEYEV_REPEAT) == 8, "8 repeats by 1 s: %d", count(KEYEV_REPEAT));
    CHECK(log_[nlog - 1].n == 8, "numbered 1, 2, ...");
    CHECK(count(KEYEV_HOLD) == 0, "an arrow never holds");
    // a stall (a flash erase) gives one repeat, not a burst
    int before = count(KEYEV_REPEAT);
    t += 800;
    run(KEY_RIGHT, 20);
    CHECK(count(KEYEV_REPEAT) == before + 1, "a stall: one repeat");
    run(0, 100);
}

static void test_missed_scan(void) {
    reset();
    run(KEY_UP, 100);
    run(0, 20);  // one scan without the key: contact bounce
    run(KEY_UP, 100);
    CHECK(count(KEYEV_PRESS) == 1 && count(KEYEV_RELEASE) == 0, "a single missed scan is not a release");
    run(0, 20);
    run(KEY_UP, 20);
    run(0, 60);
    CHECK(count(KEYEV_RELEASE) == 1, "a real release");
    // an unknown or two-key code counts as no key
    reset();
    run(KEY_F3, 100);
    run(KEY_COMBO_19, 100);
    CHECK(count(KEYEV_RELEASE) == 1, "a two-key code ends the press");
}

static void test_other_key(void) {
    reset();
    run(KEY_F1, 100);
    run(KEY_F2, 100);
    CHECK(nlog == 3 && log_[1].type == KEYEV_RELEASE && log_[1].key == KEY_F1 && log_[2].type == KEYEV_PRESS &&
              log_[2].key == KEY_F2,
          "F1 released, F2 pressed (%d events)", nlog);
    run(KEY_F2, 1000);
    CHECK(count(KEYEV_HOLD) == 1, "the new key's own hold timing");
}

static void test_cancel(void) {
    reset();
    run(KEY_F3, 100);
    keyev_cancel(&k);
    run(KEY_F3, 2000);
    CHECK(count(KEYEV_HOLD) == 0, "a cancelled press never holds");
    run(0, 100);
    CHECK(count(KEYEV_RELEASE) == 1, "but is released");
    CHECK(log_[nlog - 1].type == KEYEV_RELEASE && log_[nlog - 1].muted, "marked muted (it only woke the screen)");
    run(KEY_UP, 100);
    keyev_cancel(&k);
    run(KEY_UP, 1000);
    CHECK(count(KEYEV_REPEAT) == 0, "nor repeats");
    run(0, 100);
    run(KEY_F3, 1100);
    CHECK(count(KEYEV_HOLD) == 1, "the next press is normal again");
    run(0, 100);
    CHECK(log_[nlog - 1].type == KEYEV_RELEASE && !log_[nlog - 1].muted && log_[nlog - 1].n == 1, "a held release: n 1");
}

static void test_inject(void) {
    reset();
    CHECK(keyev_inject(&k, KEY_MODE, 0, t), "inject");
    CHECK(!keyev_inject(&k, KEY_F1, 0, t), "refused while one is down");
    run(0, 200);
    CHECK(nlog == 2 && log_[0].type == KEYEV_PRESS && log_[0].injected && log_[0].key == KEY_MODE, "injected press");
    CHECK(log_[1].type == KEYEV_RELEASE && log_[1].held_ms >= 100 && log_[1].held_ms < 140, "default 100 ms: %lu",
          (unsigned long)log_[1].held_ms);
    CHECK(keyev_inject(&k, KEY_F1, 20, t) && !keyev_inject(&k, 0, 0, t) && !keyev_inject(&k, 19, 0, t), "range");
    run(0, 100);
    CHECK(log_[nlog - 1].held_ms >= 30 && log_[nlog - 1].held_ms < 60, "short presses last at least 30 ms: %lu",
          (unsigned long)log_[nlog - 1].held_ms);

    reset();
    keyev_inject(&k, KEY_F3, 1200, t);
    run(0, 1400);
    CHECK(count(KEYEV_HOLD) == 1 && log_[1].type == KEYEV_HOLD && log_[1].key == KEY_F3, "an injected 1.2 s press holds");
    CHECK(log_[1].injected, "flagged injected");

    reset();
    keyev_inject(&k, KEY_DOWN, 1000, t);
    run(0, 1200);
    CHECK(count(KEYEV_REPEAT) == 8, "an injected arrow repeats: %d", count(KEYEV_REPEAT));

    reset();
    keyev_inject(&k, KEY_AUTO, 999999, t);
    run(0, 11000);
    CHECK(count(KEYEV_RELEASE) == 1 && log_[nlog - 1].held_ms <= 10100, "capped at 10 s: %lu",
          (unsigned long)log_[nlog - 1].held_ms);
}

static void test_names(void) {
    CHECK(keyev_by_name("F1") == KEY_F1 && keyev_by_name("f4") == KEY_F4, "F keys");
    CHECK(keyev_by_name("Up") == KEY_UP && keyev_by_name("RIGHT") == KEY_RIGHT, "arrows");
    CHECK(keyev_by_name("MENU") == KEY_SYSTEM && keyev_by_name("syst") == KEY_SYSTEM, "OpenOSC's MENU is System");
    CHECK(keyev_by_name("HOLD") == KEY_PLAY && keyev_by_name("REL") == KEY_TRIG, "HOLD, REL");
    CHECK(keyev_by_name("meas") == KEY_MEASURE && keyev_by_name("CH1/2") == KEY_CH12, "Measure, CH1/2");
    CHECK(keyev_by_name("nope") == 0 && keyev_by_name("") == 0 && keyev_by_name("F") == 0 && keyev_by_name("F11") == 0,
          "unknown");
}

int main(void) {
    test_tap();
    test_hold();
    test_repeat();
    test_missed_scan();
    test_other_key();
    test_cancel();
    test_inject();
    test_names();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
