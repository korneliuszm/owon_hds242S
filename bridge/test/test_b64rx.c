// Host test of the B64 line decoder (main/b64rx.h): the scope's binary replies, sent on the UART as "B64 <base64>\r\n" lines,
// reach the host as the bytes USB carries, in any split, between text lines that pass untouched; damage never shifts later
// replies. The scope's real encoder against it: tests/test_flow_link.c.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "b64rx.h"

static int fails;
#define CHECK(c)                                              \
  do {                                                        \
    if (!(c)) {                                               \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
      fails++;                                                \
    }                                                         \
  } while (0)

static uint32_t seed = 12345;
static uint32_t rnd(void) {
  seed = seed * 1103515245U + 12345U;
  return seed >> 8;
}

// The scope's line for bytes P (src/uart_scpi.c: "B64 ", padded base64, "\r\n")
static size_t b64_line(const uint8_t *p, size_t n, uint8_t *out) {
  static const char tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t o = 0;
  memcpy(out, "B64 ", 4);
  o = 4;
  for (size_t i = 0; i < n; i += 3) {
    size_t k = n - i < 3 ? n - i : 3;
    uint32_t v = (uint32_t)p[i] << 16 | (k > 1 ? (uint32_t)p[i + 1] << 8 : 0) | (k > 2 ? p[i + 2] : 0);
    out[o++] = (uint8_t)tab[v >> 18 & 63];
    out[o++] = (uint8_t)tab[v >> 12 & 63];
    out[o++] = k > 1 ? (uint8_t)tab[v >> 6 & 63] : '=';
    out[o++] = k > 2 ? (uint8_t)tab[v & 63] : '=';
  }
  out[o++] = '\r';
  out[o++] = '\n';
  return o;
}

static uint8_t in[200000], want[200000], got[200000 + B64RX_SLACK];

// IN[0..n) through the decoder in pieces of 1..maxpiece bytes (0: every size in turn); checks the output bound per call
static size_t feed(struct b64rx *s, const uint8_t *p, size_t n, size_t maxpiece) {
  size_t o = 0, step = 1;
  for (size_t i = 0; i < n;) {
    size_t k = maxpiece ? 1 + rnd() % maxpiece : step++ % 37 + 1;
    if (k > n - i) k = n - i;
    static uint8_t out[300 + B64RX_SLACK + 8];
    memset(out, 0xA5, sizeof out);
    size_t m = b64rx_feed(s, p + i, k, out);
    CHECK(m <= k + B64RX_SLACK);
    CHECK(out[k + B64RX_SLACK] == 0xA5);  // nothing written past the room the caller gives
    memcpy(got + o, out, m);
    o += m;
    i += k;
  }
  return o;
}

// Text and binary replies in a row, as a session gives them
static void test_mixed(void) {
  static const char *const text[] = {"FreeHDS,HDS25S,SER,0.18.0\r\n", "B\r\n", "B6\r\n", "B64\r\n", "B64x 1\r\n",
                                     "B6 4\r\n", "BB64 AAAA\r\n", "1.234e-03\r\n", "2kΩ\r\n", "error\r\n", "\r\n",
                                     "LOG END 10 0\r\n", "x B64 AAAA\r\n"};
  for (size_t piece = 0; piece <= 300; piece += piece < 8 ? 1 : 73) {
    struct b64rx s;
    b64rx_init(&s);
    size_t n = 0, w = 0;
    unsigned blocks = 0;
    for (unsigned r = 0; r < 60; r++) {
      if (rnd() % 2) {
        const char *t = text[rnd() % (sizeof text / sizeof text[0])];
        memcpy(in + n, t, strlen(t));
        memcpy(want + w, t, strlen(t));
        n += strlen(t);
        w += strlen(t);
      } else {
        size_t len = r == 7 ? 0 : r == 9 ? 40000 : rnd() % 700;  // empty, a PNG's worth, a block
        uint8_t *b = want + w;
        for (size_t i = 0; i < len; i++) b[i] = (uint8_t)rnd();
        if (len > 2) b[len - 1] = '\n', b[0] = '#';  // a block and its newline: also "\r\n" and "B64 " inside the data
        if (len > 10) memcpy(b + 3, "\r\nB64 ", 6);
        n += b64_line(b, len, in + n);
        w += len;
        blocks++;
      }
    }
    size_t o = feed(&s, in, n, piece);
    CHECK(o == w && memcmp(got, want, w) == 0);
    CHECK(s.lines == blocks && s.bad == 0 && s.state == B64RX_START);
  }
}

// Every length's padding, every split point of a short line
static void test_lengths(void) {
  for (size_t len = 0; len < 40; len++) {
    uint8_t b[40], line[80];
    for (size_t i = 0; i < len; i++) b[i] = (uint8_t)(i * 37 + len);
    size_t n = b64_line(b, len, line);
    for (size_t cut = 0; cut <= n; cut++) {
      struct b64rx s;
      b64rx_init(&s);
      uint8_t out[160];
      size_t o = b64rx_feed(&s, line, cut, out);
      o += b64rx_feed(&s, line + cut, n - cut, out + o);
      CHECK(o == len && memcmp(out, b, len) == 0 && s.lines == 1 && s.bad == 0);
    }
  }
}

// Damage: what was decoded has gone out, the rest of that line is dropped, the next reply is whole
static void test_damage(void) {
  static const char *const bad[] = {
      "B64 AAE\r\n",       // a character lost: the quad is cut at the line end
      "B64 A*EC\r\n",      // a stray character
      "B64 AA=A\r\n",      // data after padding
      "B64 AAEC=\r\n",     // padding of a whole quad
      "B64 AQ==AAAA\r\n",  // data after the padded quad
      "B64 A===\r\n",      // one character and padding
  };
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    struct b64rx s;
    b64rx_init(&s);
    uint8_t out[64];
    size_t o = b64rx_feed(&s, (const uint8_t *)bad[i], strlen(bad[i]), out);
    CHECK(o <= 3 && s.bad == 1 && s.lines == 0);
    o = b64rx_feed(&s, (const uint8_t *)"B64 AAECAw==\r\nok\r\n", 18, out);
    CHECK(o == 8 && memcmp(out, "\x00\x01\x02\x03ok\r\n", 8) == 0 && s.bad == 1 && s.lines == 1);
  }
  // bytes lost on the UART mid-line: the rest of the line goes, the next reply is in step
  struct b64rx s;
  b64rx_init(&s);
  uint8_t out[64];
  size_t o = b64rx_feed(&s, (const uint8_t *)"B64 AAEC", 8, out);
  CHECK(o == 3);
  b64rx_lost(&s);
  o = b64rx_feed(&s, (const uint8_t *)"AwQFBgcI\r\n1\r\n", 13, out);
  CHECK(o == 3 && memcmp(out, "1\r\n", 3) == 0 && s.bad == 1);
  b64rx_lost(&s);  // between lines: text is not affected
  o = b64rx_feed(&s, (const uint8_t *)"2\r\n", 3, out);
  CHECK(o == 3 && s.bad == 1);
}

int main(void) {
  test_lengths();
  test_mixed();
  test_damage();
  printf("%s\n", fails ? "bridge b64rx: FAILED" : "bridge b64rx: OK");
  return fails != 0;
}
