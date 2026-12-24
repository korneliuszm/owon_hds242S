// Awake while a host's query waits for its reply (docs/bridge-ota.md "Slow replies"): the bridge light-sleeps between BLE
// events with no UART wake, so a reply that starts after the usual 2 s would be lost. The scope answers a line with one
// reply line exactly when one of its ';' parts has a header ending in '?' (src/scpi.c), so those lines are counted out
// and the reply lines back; bounded, as a line can go unanswered (dropped by the scope, lost). Header-only:
// bridge/test/test_replywait.c.
#ifndef REPLYWAIT_H
#define REPLYWAIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define REPLYWAIT_MS 10000U       // awake this long at most after the last query line or reply line
#define REPLYWAIT_ALL_MS 20000U   // and after the oldest owed line, once replies come: room for two slow ones in turn
#define REPLYWAIT_LINE_MAX 256U   // the scope's SCPI_LINE_MAX: a longer line is dropped whole, unanswered

// The host's line being read (the host task's alone)
struct replywait_line {
  uint8_t phase;  // 0: before a header, 1: in it, 2: after it (parameters)
  char last;      // the header's last character so far
  char quote;     // inside a quoted string: its quote
  bool query;     // a part of this line asks for a reply
  uint16_t len;
};

// What is owed (shared: the caller serialises these calls)
struct replywait {
  uint32_t pending;   // query lines sent whose reply line has not come
  uint32_t since_ms;  // the last query line out or reply line in
  uint32_t owed_ms;   // when pending last left 0: the oldest one's age, as a reply doesn't say which line it answers
  bool heard;         // since_ms is a reply line's
  uint32_t expired;   // waits that ran out with replies owed
};

static inline void replywait_header_end(struct replywait_line *l) {
  if (l->phase == 1 && l->last == '?') l->query = true;
}

// The host's bytes as forwarded to the scope: how many lines ended here that the scope will answer
static inline unsigned replywait_scan(struct replywait_line *l, const uint8_t *p, size_t n) {
  unsigned lines = 0;
  for (size_t i = 0; i < n; i++) {
    char c = (char)p[i];
    if (c == '\r') continue;  // the scope's line receiver drops it
    if (c == '\n') {
      replywait_header_end(l);
      if (l->query && l->len <= REPLYWAIT_LINE_MAX) lines++;
      *l = (struct replywait_line){0};
      continue;
    }
    l->len = l->len < 0xFFFFU ? (uint16_t)(l->len + 1U) : l->len;
    if (!l->quote && c == ';') {  // quotes matter only here; the header is the part's first word, as scpi.c run() takes it
      replywait_header_end(l);
      l->phase = 0;
      continue;
    }
    if (l->quote) {
      if (c == l->quote) l->quote = 0;
    } else if (c == '"' || c == '\'') {
      l->quote = c;
    }
    if (c == ' ' || c == '\t') {
      replywait_header_end(l);
      if (l->phase == 1) l->phase = 2;
    } else if (l->phase < 2) {
      l->phase = 1;
      l->last = c;
    }
  }
  return lines;
}

// Ms the bridge should still stay awake for the replies owed; 0 when none (a wait that ran out is given up). A line never
// answered leaves one owed behind every later reply, so after a reply the oldest one's age counts too
static inline uint32_t replywait_left(struct replywait *w, uint32_t now_ms) {
  if (!w->pending) return 0;
  uint32_t gone = now_ms - w->since_ms, age = now_ms - w->owed_ms;
  if (gone >= REPLYWAIT_MS || (w->heard && age >= REPLYWAIT_ALL_MS)) {
    w->pending = 0;
    w->expired++;
    return 0;
  }
  uint32_t left = REPLYWAIT_MS - gone;
  return w->heard && REPLYWAIT_ALL_MS - age < left ? REPLYWAIT_ALL_MS - age : left;
}

// LINES query lines went to the scope
static inline void replywait_sent(struct replywait *w, unsigned lines, uint32_t now_ms) {
  if (!lines) return;
  replywait_left(w, now_ms);  // an old wait that ran out is not carried on
  if (!w->pending) w->owed_ms = now_ms;
  w->pending += lines;
  w->since_ms = now_ms;
  w->heard = false;
}

// LINES reply lines came back (each '\n' the scope sent toward the host)
static inline void replywait_replied(struct replywait *w, unsigned lines, uint32_t now_ms) {
  if (!lines || !w->pending) return;
  replywait_left(w, now_ms);
  w->pending = lines < w->pending ? w->pending - lines : 0;
  w->since_ms = now_ms;
  w->heard = true;
}

#endif
