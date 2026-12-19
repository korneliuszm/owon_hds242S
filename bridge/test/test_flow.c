// Host test of the bridge's flow control (main/flow.h) and FIFO (main/fifo.h) against a model of the scope and a slow radio;
// run by tests/test_bridge_flow.py. The scope's side here is a minimal model (the real one is tested in FreeHDS,
// tests/test_flow_link.c, with these same headers): it sends one byte per 21.7 us until it sees XOFF, a main-loop pass later,
// goes on at XON, and ends a pause 1 s after the last XOFF.
#include <stdio.h>
#include <stdlib.h>

#include "fifo.h"
#include "flow.h"

static int fails;
#define CHECK(c)                                              \
  do {                                                        \
    if (!(c)) {                                               \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
      fails++;                                                \
    }                                                         \
  } while (0)

static void test_marks(void) {
  struct flow f;
  static const uint32_t caps[] = {8192, 16384, 32768, 65536, 100352, 131072};
  for (unsigned i = 0; i < sizeof caps / sizeof caps[0]; i++) {
    flow_init(&f, caps[i]);
    CHECK(f.high + FLOW_HEADROOM_MIN <= caps[i]);  // never less than 6 KB of room above the high mark
    CHECK(f.low >= 1024 && f.low < f.high);
    CHECK(f.high >= caps[i] * 3 / 4 - 1 || caps[i] <= 16384);  // the 6 KB floor rules below 48 KB
  }
  flow_init(&f, 131072);
  CHECK(f.high == 114688 && f.low == 28672);
  flow_init(&f, 8192);
  CHECK(f.high == 2048 && f.low == 1024);
}

static void test_steps(void) {
  struct flow f;
  flow_init(&f, 8192);
  CHECK(flow_step(&f, 0, 0) == FLOW_NONE && flow_step(&f, f.high - 1, 10) == FLOW_NONE);  // no byte below the mark
  CHECK(flow_step(&f, f.high, 20) == FLOW_SEND_XOFF && f.paused);
  CHECK(flow_step(&f, f.high + 100, 30) == FLOW_NONE);
  CHECK(flow_step(&f, f.high, 20 + FLOW_REPEAT_MS) == FLOW_REPEAT_XOFF);  // held: repeated
  CHECK(flow_step(&f, f.low + 1, 20 + FLOW_REPEAT_MS + 1) == FLOW_NONE);  // hysteresis
  CHECK(flow_step(&f, f.low, 700) == FLOW_SEND_XON && !f.paused && f.last_pause_ms == 680);
  CHECK(flow_step(&f, 0, 701) == FLOW_NONE);
  CHECK(flow_step(&f, 0, 700 + FLOW_REPEAT_MS) == FLOW_REPEAT_XON);  // then XON twice more, 250 ms apart, and quiet
  CHECK(flow_step(&f, 0, 700 + 2 * FLOW_REPEAT_MS) == FLOW_REPEAT_XON);
  CHECK(flow_step(&f, 0, 700 + 3 * FLOW_REPEAT_MS) == FLOW_NONE && !flow_busy(&f));
  // a new pause during the repeats stops them
  flow_init(&f, 8192);
  flow_step(&f, f.high, 0);
  flow_step(&f, 0, 10);
  CHECK(flow_step(&f, f.high, 20) == FLOW_SEND_XOFF && f.xon_left == 0);
  // the clock wrapping round
  flow_init(&f, 8192);
  CHECK(flow_step(&f, f.high, 0xFFFFFF00U) == FLOW_SEND_XOFF);
  CHECK(flow_step(&f, f.high, 0xFFFFFF00U + FLOW_REPEAT_MS) == FLOW_REPEAT_XOFF);
  CHECK(flow_byte(FLOW_SEND_XOFF) == 0x13 && flow_byte(FLOW_REPEAT_XOFF) == 0x13 && flow_byte(FLOW_SEND_XON) == 0x11 &&
        flow_byte(FLOW_REPEAT_XON) == 0x11 && flow_byte(FLOW_NONE) == 0);
}

static void test_fifo(void) {
  static uint8_t mem[64];
  struct fifo q;
  fifo_init(&q, mem, 64);
  uint8_t in[100], out[100];
  for (int i = 0; i < 100; i++) in[i] = (uint8_t)i;
  CHECK(fifo_put(&q, in, 40) == 40 && fifo_level(&q) == 40);
  const uint8_t *p;
  CHECK(fifo_peek(&q, &p) == 40 && p == mem);
  fifo_take(&q, 30);
  CHECK(fifo_put(&q, in + 40, 50) == 50 && fifo_level(&q) == 60 && q.peak == 60);  // wraps
  uint32_t n = 0, k;
  while ((k = fifo_peek(&q, &p)) != 0) {
    for (uint32_t i = 0; i < k; i++) out[n + i] = p[i];
    n += k;
    fifo_take(&q, k);
  }
  CHECK(n == 60);
  for (uint32_t i = 0; i < n; i++) CHECK(out[i] == 30 + i);
  CHECK(fifo_put(&q, in, 100) == 64 && q.dropped == 36 && fifo_level(&q) == 64);  // full: the rest counted
  // any size, the indices wrapping round 2 * cap many times, full against empty
  static uint8_t odd[1000];
  fifo_init(&q, odd, 1000);
  uint32_t want = 0, got = 0;
  for (int round = 0; round < 5000; round++) {
    uint8_t blk[300];
    uint32_t n = (uint32_t)(rand() % 300);
    for (uint32_t i = 0; i < n; i++) blk[i] = (uint8_t)(want + i);
    uint32_t k = fifo_put(&q, blk, n);
    want += k;
    CHECK(fifo_level(&q) <= 1000);
    if (rand() % 3) {
      while ((k = fifo_peek(&q, &p)) != 0 && rand() % 4) {
        uint32_t t = k < 200 ? k : 200;
        for (uint32_t i = 0; i < t; i++) CHECK(p[i] == (uint8_t)(got + i));
        got += t;
        fifo_take(&q, t);
      }
    }
    CHECK(fifo_level(&q) == want - got);
  }
  fifo_init(&q, odd, 1000);
  CHECK(fifo_put(&q, in, 100) == 100 && fifo_level(&q) == 100);
  static uint8_t full[1000];
  CHECK(fifo_put(&q, full, 1000) == 900 && fifo_level(&q) == 1000 && fifo_put(&q, full, 1) == 0);  // full is not empty
  fifo_take(&q, fifo_peek(&q, &p));
  CHECK(fifo_level(&q) == 0 || fifo_level(&q) < 1000);
}

// --- a screenshot against a slow radio ---------------------------------------------------------------------

struct sim {
  uint32_t fifo_cap;
  uint32_t radio_bps;       // what the radio carries
  uint32_t radio_event_ms;  // connection interval: the radio takes its share in one burst per event
  uint32_t stall_from, stall_ms;  // the radio carries nothing for a while (a lost link)
  int drop_first_xon;       // lose this many XON bytes on the way to the scope
  uint32_t total;           // bytes the scope has to send
  uint32_t scope_latency_ms;  // a main-loop pass before the scope sees a flow byte
};

struct result {
  uint32_t delivered, lost, fifo_peak, ring_peak, ms, xoff, xon, repeats, timeouts, bad_order;
};

#define DRV_RING 8192U  // the UART driver's ring in front of the FIFO

static struct result run(const struct sim *s) {
  static uint8_t fmem[131072];
  struct fifo q;
  struct flow f;
  fifo_init(&q, fmem, s->fifo_cap);
  flow_init(&f, s->fifo_cap);
  struct result r = {0};
  uint32_t produced = 0, taken = 0, delivered_to = 0;  // stream positions: accepted by the driver's ring, moved into the FIFO, sent by the radio
  bool scope_paused = false;
  uint32_t pause_since = 0, acc = 0, radio_credit = 0;
  int xons_to_lose = s->drop_first_xon;
  struct {
    uint32_t at;
    uint8_t b;
  } wire[64];
  unsigned nw = 0;
  uint32_t sent = 0;  // what the scope has put on the line
  uint8_t seqbuf[1024];
  for (uint32_t t = 0; t < 60000; t++) {
    for (unsigned i = 0; i < nw;) {  // flow bytes reaching the scope
      if (wire[i].at <= t) {
        scope_paused = wire[i].b == FLOW_XOFF;
        if (scope_paused) pause_since = t;
        wire[i] = wire[--nw];
      } else {
        i++;
      }
    }
    if (scope_paused && t - pause_since >= 1000) {  // the scope ends a pause nobody refreshed
      scope_paused = false;
      r.timeouts++;
    }
    if (!scope_paused && sent < s->total) {  // 46,080 bytes a second
      acc += 4608;
      uint32_t n = acc / 100;
      acc %= 100;
      if (n > s->total - sent) n = s->total - sent;
      sent += n;
      for (uint32_t i = 0; i < n; i++) {
        if (produced - taken < DRV_RING) produced++;
        else r.lost++;
      }
      if (produced - taken > r.ring_peak) r.ring_peak = produced - taken;
    }
    while (produced != taken) {  // the UART task: the driver's ring into the FIFO
      uint32_t n = produced - taken < sizeof seqbuf ? produced - taken : (uint32_t)sizeof seqbuf;
      for (uint32_t i = 0; i < n; i++) seqbuf[i] = (uint8_t)(taken + i);
      uint32_t k = fifo_put(&q, seqbuf, n);
      taken += k;
      if (k < n) break;  // the FIFO is full: the rest waits in the ring (counted as lost if that overflows)
    }
    enum flow_action a = flow_step(&f, fifo_level(&q), t);  // the real code checks after each put and take, and every 10 ms
    if (a != FLOW_NONE) {
      r.xoff += a == FLOW_SEND_XOFF;
      r.xon += a == FLOW_SEND_XON;
      r.repeats += a == FLOW_REPEAT_XOFF || a == FLOW_REPEAT_XON;
      if (a == FLOW_SEND_XON && xons_to_lose > 0) {
        xons_to_lose--;  // lost on the wire
      } else if (nw < 64) {
        wire[nw].at = t + s->scope_latency_ms;
        wire[nw++].b = flow_byte(a);
      }
    }
    bool stalled = t >= s->stall_from && t < s->stall_from + s->stall_ms;  // the radio: one burst per connection event
    if (stalled) radio_credit = 0;
    else if (t % s->radio_event_ms == 0) radio_credit = s->radio_bps * s->radio_event_ms / 1000U;
    while (radio_credit && fifo_level(&q)) {
      const uint8_t *p;
      uint32_t k = fifo_peek(&q, &p);
      if (k > 244) k = 244;
      if (k > radio_credit) k = radio_credit;
      for (uint32_t i = 0; i < k; i++) r.bad_order += p[i] != (uint8_t)(delivered_to + i);
      delivered_to += k;
      r.delivered += k;
      radio_credit -= k;
      fifo_take(&q, k);
    }
    if (sent == s->total && produced == taken && !fifo_level(&q)) {
      r.ms = t;
      break;
    }
  }
  r.fifo_peak = q.peak;
  return r;
}

static void test_screenshot(void) {
  struct sim s = {.fifo_cap = 131072, .radio_bps = 20000, .radio_event_ms = 30, .total = 204816, .scope_latency_ms = 10};
  struct result r = run(&s);
  printf("128K FIFO, 20 kB/s radio: %u ms, peak %u, xoff %u\n", r.ms, r.fifo_peak, r.xoff);
  CHECK(r.delivered == s.total && r.lost == 0 && r.bad_order == 0 && r.fifo_peak < s.fifo_cap);
  CHECK(r.ms > 10000 && r.ms < 11000);  // the radio decides: 205 KB at 20 kB/s
  // a small FIFO: the scope is paused and nothing is lost either
  s.fifo_cap = 8192;
  r = run(&s);
  printf("8K FIFO, 20 kB/s radio: %u ms, peak %u, xoff %u xon %u repeats %u timeouts %u ring peak %u\n", r.ms, r.fifo_peak, r.xoff, r.xon,
         r.repeats, r.timeouts, r.ring_peak);
  CHECK(r.delivered == s.total && r.lost == 0 && r.bad_order == 0 && r.xoff > 10 && r.timeouts == 0);
  CHECK(r.ring_peak < 8192 && r.fifo_peak <= s.fifo_cap);
  // a radio faster than the line: no pause at all
  s.radio_bps = 60000;
  r = run(&s);
  CHECK(r.delivered == s.total && r.xoff == 0 && r.ms < 5000);
  // the scope takes 100 ms to see a flow byte (a long main-loop pass)
  s.radio_bps = 20000;
  s.scope_latency_ms = 100;
  r = run(&s);
  CHECK(r.delivered == s.total && r.lost == 0 && r.ring_peak < 8192);
  // a stalled radio (a link that drops and returns): the scope is held, never lost
  s.scope_latency_ms = 10;
  s.stall_from = 2000;
  s.stall_ms = 1500;
  r = run(&s);
  CHECK(r.delivered == s.total && r.lost == 0 && r.timeouts == 0);
  // lost XON bytes: the repeats bring the scope back before its own timeout
  s.stall_ms = 0;
  s.fifo_cap = 16384;
  s.drop_first_xon = 3;
  r = run(&s);
  printf("lost XONs: %u ms, repeats %u, timeouts %u\n", r.ms, r.repeats, r.timeouts);
  CHECK(r.delivered == s.total && r.lost == 0 && r.timeouts == 0);
}

int main(void) {
  test_marks();
  test_steps();
  test_fifo();
  test_screenshot();
  printf("%s\n", fails ? "bridge flow: FAILED" : "bridge flow: OK");
  return fails != 0;
}
