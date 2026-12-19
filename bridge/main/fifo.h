// A single-producer, single-consumer byte FIFO over a block the caller owns, of any size: the UART task puts what the scope
// sends, the notify task takes it out for the radio. Hardware-free; tests/test_bridge_flow.py compiles it.
// The indices run over 0 .. 2 * cap - 1, so a full FIFO and an empty one differ and no power of two is needed.
#pragma once
#include <stdint.h>
#include <string.h>

struct fifo {
  uint8_t *buf;
  uint32_t cap;
  uint32_t head, tail;     // producer's and consumer's index
  uint32_t peak, dropped;  // producer side only
};

static inline void fifo_init(struct fifo *f, uint8_t *buf, uint32_t cap) {
  f->buf = buf;
  f->cap = cap;
  f->head = f->tail = f->peak = f->dropped = 0;
}

static inline uint32_t fifo_adv(const struct fifo *f, uint32_t i, uint32_t n) {
  i += n;
  return i >= 2U * f->cap ? i - 2U * f->cap : i;
}

static inline uint32_t fifo_span(const struct fifo *f, uint32_t head, uint32_t tail) {
  return head >= tail ? head - tail : head + 2U * f->cap - tail;
}

static inline uint32_t fifo_level(const struct fifo *f) {
  return fifo_span(f, __atomic_load_n(&f->head, __ATOMIC_ACQUIRE), __atomic_load_n(&f->tail, __ATOMIC_ACQUIRE));
}

// Producer: stores what fits, counts the rest as dropped; returns the bytes stored
static inline uint32_t fifo_put(struct fifo *f, const uint8_t *p, uint32_t n) {
  uint32_t head = f->head, room = f->cap - fifo_span(f, head, __atomic_load_n(&f->tail, __ATOMIC_ACQUIRE));
  uint32_t k = n < room ? n : room;
  uint32_t at = head >= f->cap ? head - f->cap : head, first = f->cap - at < k ? f->cap - at : k;
  memcpy(f->buf + at, p, first);
  memcpy(f->buf, p + first, k - first);
  head = fifo_adv(f, head, k);
  __atomic_store_n(&f->head, head, __ATOMIC_RELEASE);
  f->dropped += n - k;
  uint32_t level = fifo_span(f, head, __atomic_load_n(&f->tail, __ATOMIC_ACQUIRE));
  if (level > f->peak) f->peak = level;
  return k;
}

// Consumer: the bytes waiting up to the end of the block (a wrap needs a second call), without taking them
static inline uint32_t fifo_peek(const struct fifo *f, const uint8_t **p) {
  uint32_t tail = f->tail, n = fifo_span(f, __atomic_load_n(&f->head, __ATOMIC_ACQUIRE), tail);
  uint32_t at = tail >= f->cap ? tail - f->cap : tail;
  *p = f->buf + at;
  return n < f->cap - at ? n : f->cap - at;
}

static inline void fifo_take(struct fifo *f, uint32_t n) { __atomic_store_n(&f->tail, fifo_adv(f, f->tail, n), __ATOMIC_RELEASE); }
