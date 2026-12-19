// Text made as a stream, of which only a window is kept: the generator writes the whole text, the bytes outside
// [base, base + n) are counted and dropped. A virtual file of fixed size is read a sector at a time without a buffer.
#ifndef TEXTWIN_H
#define TEXTWIN_H

#include <stdbool.h>
#include <stdint.h>

struct tw {
    uint8_t *dst;
    uint32_t base, n, pos;
};

void tw_init(struct tw *w, uint8_t *dst, uint32_t base, uint32_t n);
void tw_chr(struct tw *w, char c);
void tw_str(struct tw *w, const char *s);
void tw_u(struct tw *w, uint32_t v);                 // decimal
void tw_i(struct tw *w, int32_t v);
void tw_hex(struct tw *w, uint32_t v, unsigned digits);
void tw_kv(struct tw *w, const char *key, const char *value);   // "key=value\n"
void tw_kvu(struct tw *w, const char *key, uint32_t value);
void tw_kvi(struct tw *w, const char *key, int32_t value);
void tw_pad(struct tw *w, uint32_t total);           // spaces up to TOTAL bytes, the last a line feed

#endif
