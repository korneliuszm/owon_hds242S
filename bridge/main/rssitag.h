// The BLE level for OpenOSC's SYST:WIRE:RSSI? (docs/bridge-ota.md "Signal level"): a host line holding only that query
// reaches the scope with the bridge's RSSI appended ("SYST:WIRE:RSSI? -67"), so the scope answers it in turn with the
// other replies. The bridge's only change to a host's bytes. Header-only: tests/test_zoyi_scpi.c.
#ifndef RSSITAG_H
#define RSSITAG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define RSSITAG_LINE 24  // a longer line is never the query alone

struct rssitag {
  char line[RSSITAG_LINE];
  uint8_t len;
  bool over;
};

static inline char rssitag_up(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c; }

// S[0..n): the query alone, in either form and any case, with a leading ':' and blanks around it
static inline bool rssitag_is_query(const char *s, size_t n) {
  static const char *const forms[] = {"SYST:WIRE:RSSI?", "SYSTEM:WIRE:RSSI?"};
  size_t a = 0;
  while (a < n && (s[a] == ' ' || s[a] == '\t')) a++;
  if (a < n && s[a] == ':') a++;
  while (n > a && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
  for (size_t f = 0; f < 2; f++) {
    const char *w = forms[f];
    size_t i = 0;
    while (a + i < n && w[i] && rssitag_up(s[a + i]) == w[i]) i++;
    if (a + i == n && !w[i]) return true;
  }
  return false;
}

// One byte from the host, before it is forwarded: true when the tag goes out ahead of it (the line ending the query)
static inline bool rssitag_byte(struct rssitag *t, uint8_t c) {
  if (c == '\n' || c == '\r') {
    bool hit = !t->over && rssitag_is_query(t->line, t->len);
    t->len = 0;
    t->over = false;
    return hit;
  }
  if (t->len < RSSITAG_LINE) t->line[t->len++] = (char)c;
  else t->over = true;
  return false;
}

// The tag for a level in dBm, " -67", into OUT (8 bytes); 0 for HCI's 127 (unavailable) or another out-of-range value
static inline int rssitag_text(char *out, int dbm) {
  if (dbm > 0 || dbm < -127) return 0;
  return snprintf(out, 8, " %d", dbm);
}

#endif
