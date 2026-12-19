// The scope's binary replies back into the bytes USB carries (docs/bridge-ota.md "Binary replies"): on USART0 the scope
// sends each as one line "B64 <padded base64>\r\n" (src/uart_scpi.c), and a BLE host gets the decoded bytes, the line's own
// "\r\n" dropped; every other line passes untouched. Streaming, a few bytes of state, for the UART task between the clock
// sync's capture and the FIFO. Header-only: bridge/test/test_b64rx.c, and tests/test_flow_link.c with the scope's real code.
#ifndef B64RX_H
#define B64RX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define B64RX_SLACK 3U  // out needs room for n + this: a held "B64" that turns out to be text goes out with the next byte

enum b64rx_state { B64RX_START, B64RX_PREFIX, B64RX_TEXT, B64RX_DATA, B64RX_END, B64RX_SKIP };

struct b64rx {
  uint8_t state;    // enum b64rx_state
  uint8_t matched;  // B64RX_PREFIX: characters of "B64 " seen at the line's start
  uint8_t n, pad;   // B64RX_DATA: characters of the current quad, '=' among them
  uint32_t acc;
  uint32_t lines, bad;  // B64 lines decoded whole; lines damaged (a stray character, a cut quad, bytes lost)
};

static inline void b64rx_init(struct b64rx *s) { *s = (struct b64rx){0}; }

static inline int b64rx_val(uint8_t c) {
  return c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
       : c == '+' ? 62 : c == '/' ? 63 : -1;
}

// A damaged B64 line: what was decoded has gone out, the rest is dropped up to its line end
static inline void b64rx_damaged(struct b64rx *s) {
  s->bad++;
  s->state = B64RX_SKIP;
}

// The UART lost bytes (driver ring or hardware FIFO overflow): a B64 line under way can no longer be decoded in step
static inline void b64rx_lost(struct b64rx *s) {
  if (s->state == B64RX_DATA || s->state == B64RX_END || s->state == B64RX_PREFIX) b64rx_damaged(s);
}

// One byte of a B64 line's body
static inline size_t b64rx_data(struct b64rx *s, uint8_t c, uint8_t *out) {
  int v = b64rx_val(c);
  if (v >= 0 && s->state == B64RX_DATA && !s->pad) {
    s->acc = s->acc << 6 | (uint32_t)v;
    if (++s->n < 4) return 0;
    out[0] = (uint8_t)(s->acc >> 16);
    out[1] = (uint8_t)(s->acc >> 8);
    out[2] = (uint8_t)s->acc;
    s->n = 0;
    s->acc = 0;
    return 3;
  }
  if (c == '=' && s->state == B64RX_DATA && s->n >= 2) {  // "xx==" or "xxx=": one or two bytes, then only the line end
    s->acc <<= 6;
    s->pad++;
    if (++s->n < 4) return 0;
    size_t k = 3U - s->pad;
    out[0] = (uint8_t)(s->acc >> 16);
    if (k > 1) out[1] = (uint8_t)(s->acc >> 8);
    s->state = B64RX_END;
    return k;
  }
  b64rx_damaged(s);
  return 0;
}

// N bytes from the scope -> OUT (room for n + B64RX_SLACK); returns the bytes for the host, in order
static inline size_t b64rx_feed(struct b64rx *s, const uint8_t *in, size_t n, uint8_t *out) {
  static const uint8_t prefix[4] = {'B', '6', '4', ' '};
  size_t o = 0;
  for (size_t i = 0; i < n; i++) {
    uint8_t c = in[i];
    switch (s->state) {
      case B64RX_START:
        if (c == prefix[0]) {
          s->state = B64RX_PREFIX;
          s->matched = 1;
          continue;
        }
        break;
      case B64RX_PREFIX:
        if (c == prefix[s->matched]) {
          if (++s->matched == 4) {
            s->state = B64RX_DATA;
            s->n = s->pad = 0;
            s->acc = 0;
          }
          continue;
        }
        for (uint8_t k = 0; k < s->matched; k++) out[o++] = prefix[k];  // text after all
        s->state = B64RX_TEXT;
        break;
      case B64RX_DATA:
      case B64RX_END:
        if (c == '\r') continue;
        if (c == '\n') {
          if (s->state == B64RX_DATA && s->n) s->bad++;  // cut inside a quad
          else s->lines++;
          s->state = B64RX_START;
          continue;
        }
        o += b64rx_data(s, c, out + o);
        continue;
      case B64RX_SKIP:
        if (c == '\n') s->state = B64RX_START;
        continue;
      default:
        break;
    }
    out[o++] = c;  // text
    s->state = c == '\n' ? B64RX_START : B64RX_TEXT;
  }
  return o;
}

#endif
