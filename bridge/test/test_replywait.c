// Host test of the reply wait (main/replywait.h): which host lines the scope answers, in any split across BLE writes, and how
// long the bridge stays awake for them. The line rule against the scope's real parser: tests/test_zoyi_scpi.c.
#include <stdio.h>
#include <string.h>

#include "replywait.h"

static int fails;
#define CHECK(c)                                              \
  do {                                                        \
    if (!(c)) {                                               \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
      fails++;                                                \
    }                                                         \
  } while (0)

static unsigned scan(const char *s) {
  struct replywait_line l = {0};
  return replywait_scan(&l, (const uint8_t *)s, strlen(s));
}

static void test_lines(void) {
  static const struct {
    const char *line;
    unsigned replies;
  } cases[] = {
      {"*IDN?\n", 1},
      {"*IDN?\r\n", 1},
      {"  :MEAS? CH1\n", 1},
      {":CHAN1:SCAL 1\n", 0},
      {"SYST:MODE ?\n", 0},  // '?' as a parameter: a setter
      {"A?;B?\n", 1},        // one reply line, the parts joined by ';'
      {"A 1;B?\n", 1},
      {"A?;B 1\n", 1},
      {"A 1;B 2\n", 0},
      {"MMEM:DATA? \"SCREENSHOTS/A;B?\"\n", 1},
      {"SAVE \"a;b?\"\n", 0},  // ';' inside quotes does not split
      {"SAVE 'x?';\n", 0},
      {"A?\"x\"\n", 0},  // the header runs to the first blank: it ends in '"'
      {"?\n", 1},        // an empty header: the scope answers "error"
      {"\n", 0},
      {";\n", 0},
      {"A\t?\n", 0},
      {"A?\t1\n", 1},
      {"*IDN?\n*IDN?\nX 1\nY?\n", 3},
      {":SYSTem:LOADer\n", 0},
      {"LOG?\n", 1},
      {"*IDN?", 0},  // not ended yet
  };
  for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
    unsigned n = scan(cases[i].line);
    if (n != cases[i].replies) printf("  %s", cases[i].line);
    CHECK(n == cases[i].replies);
    // every split across two writes gives the same
    size_t len = strlen(cases[i].line);
    for (size_t cut = 0; cut <= len; cut++) {
      struct replywait_line l = {0};
      unsigned m = replywait_scan(&l, (const uint8_t *)cases[i].line, cut);
      m += replywait_scan(&l, (const uint8_t *)cases[i].line + cut, len - cut);
      CHECK(m == cases[i].replies);
    }
  }
  // the scope drops a line over 256 characters whole: no reply
  char line[300];
  memset(line, 'X', sizeof line);
  memcpy(line, "A? ", 3);
  line[256] = '\n';
  line[257] = 0;
  CHECK(scan(line) == 1);  // 256 characters: answered
  line[256] = 'X';
  line[257] = '\n';
  line[258] = 0;
  CHECK(scan(line) == 0);
  struct replywait_line l = {0};
  CHECK(replywait_scan(&l, (const uint8_t *)line, 258) == 0 && replywait_scan(&l, (const uint8_t *)"*IDN?\n", 6) == 1);
}

static void test_wait(void) {
  struct replywait w = {0};
  CHECK(replywait_left(&w, 1000) == 0);
  replywait_sent(&w, 1, 1000);
  CHECK(replywait_left(&w, 1000) == REPLYWAIT_MS && replywait_left(&w, 4000) == REPLYWAIT_MS - 3000);
  replywait_replied(&w, 1, 6500);  // Auto Setup's late reply: in, and the wait is over
  CHECK(w.pending == 0 && replywait_left(&w, 6500) == 0 && w.expired == 0);

  // pipelined: three lines out, each reply line pays one and restarts the bound
  replywait_sent(&w, 3, 10000);
  replywait_replied(&w, 1, 12000);
  CHECK(w.pending == 2 && replywait_left(&w, 12000) == REPLYWAIT_MS);
  replywait_replied(&w, 2, 13000);
  CHECK(w.pending == 0 && replywait_left(&w, 13000) == 0);
  replywait_replied(&w, 4, 13100);  // a reply of several lines (LOG?) owes nothing back
  CHECK(w.pending == 0);

  // an unanswered line: awake for the bound, then given up and counted; a later query starts afresh
  replywait_sent(&w, 1, 20000);
  CHECK(replywait_left(&w, 20000 + REPLYWAIT_MS - 1) == 1);
  CHECK(replywait_left(&w, 20000 + REPLYWAIT_MS) == 0 && w.pending == 0 && w.expired == 1);
  replywait_sent(&w, 1, 40000);
  CHECK(w.pending == 1 && replywait_left(&w, 40000) == REPLYWAIT_MS);
  replywait_sent(&w, 1, 40000 + REPLYWAIT_MS + 5);  // the first ran out unseen: not carried on
  CHECK(w.pending == 1 && w.expired == 2);

  // the newest line has its 10 s, however old the ones before it are
  struct replywait u = {0};
  for (uint32_t t = 0; t <= 27000; t += 9000) replywait_sent(&u, 1, t);
  CHECK(u.pending == 4 && replywait_left(&u, 27000) == REPLYWAIT_MS && u.expired == 0);
  replywait_replied(&u, 4, 36000);
  CHECK(u.pending == 0 && u.expired == 0);

  // two slow replies behind each other, each within its 10 s: both waited for
  struct replywait s = {0};
  replywait_sent(&s, 1, 0);
  replywait_sent(&s, 1, 8000);
  replywait_replied(&s, 1, 9500);
  CHECK(replywait_left(&s, 18900) == 600);
  replywait_replied(&s, 1, 18900);
  CHECK(s.pending == 0 && replywait_left(&s, 18900) == 0 && s.expired == 0);

  // the ms clock wraps (49 days)
  struct replywait v = {0};
  replywait_sent(&v, 1, 0xFFFFFF00U);
  CHECK(replywait_left(&v, 0x100U) == REPLYWAIT_MS - 0x200U);
}

// A host that polls every EVERY ms, each reply TOOK ms after its line but the first line's, which never comes: how long
// after that one the bridge is last awake for a reply it doesn't owe
static uint32_t lost_line(uint32_t every, uint32_t took, uint32_t t0) {
  struct replywait w = {0};
  uint32_t last = 0;
  replywait_sent(&w, 1, t0);
  for (uint32_t t = every; t < 120000; t += every) {
    replywait_sent(&w, 1, t0 + t);
    CHECK(replywait_left(&w, t0 + t + took) == REPLYWAIT_MS - took);  // each poll's own reply is waited for in full
    replywait_replied(&w, 1, t0 + t + took);
    if (replywait_left(&w, t0 + t + took)) last = t + took;
  }
  CHECK(w.pending == 0 && w.expired == 1);
  return last;
}

static void test_lost_line(void) {
  static const uint32_t every[] = {100, 250, 1000, 3000, 9000};
  for (size_t i = 0; i < sizeof every / sizeof every[0]; i++) {
    CHECK(lost_line(every[i], 5, 1000) < REPLYWAIT_ALL_MS);
    CHECK(lost_line(every[i], 60, 0xFFFFF000U) < REPLYWAIT_ALL_MS);  // over the clock's wrap
  }
}

int main(void) {
  test_lines();
  test_wait();
  test_lost_line();
  printf("%s\n", fails ? "bridge replywait: FAILED" : "bridge replywait: OK");
  return fails != 0;
}
