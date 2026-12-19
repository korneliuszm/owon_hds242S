#include "textwin.h"

void tw_init(struct tw *w, uint8_t *dst, uint32_t base, uint32_t n) {
    w->dst = dst;
    w->base = base;
    w->n = n;
    w->pos = 0;
}

void tw_chr(struct tw *w, char c) {
    if (w->pos >= w->base && w->pos - w->base < w->n) w->dst[w->pos - w->base] = (uint8_t)c;
    w->pos++;
}

void tw_str(struct tw *w, const char *s) {
    while (*s) tw_chr(w, *s++);
}

void tw_u(struct tw *w, uint32_t v) {
    char t[10];
    unsigned n = 0;
    do {
        t[n++] = (char)('0' + v % 10U);
        v /= 10U;
    } while (v);
    while (n) tw_chr(w, t[--n]);
}

void tw_i(struct tw *w, int32_t v) {
    if (v < 0) tw_chr(w, '-');
    tw_u(w, v < 0 ? 0U - (uint32_t)v : (uint32_t)v);
}

void tw_hex(struct tw *w, uint32_t v, unsigned digits) {
    while (digits) tw_chr(w, "0123456789ABCDEF"[v >> (4 * --digits) & 0xFU]);
}

void tw_kv(struct tw *w, const char *key, const char *value) {
    tw_str(w, key);
    tw_chr(w, '=');
    tw_str(w, value);
    tw_chr(w, '\n');
}

void tw_kvu(struct tw *w, const char *key, uint32_t value) {
    tw_str(w, key);
    tw_chr(w, '=');
    tw_u(w, value);
    tw_chr(w, '\n');
}

void tw_kvi(struct tw *w, const char *key, int32_t value) {
    tw_str(w, key);
    tw_chr(w, '=');
    tw_i(w, value);
    tw_chr(w, '\n');
}

void tw_pad(struct tw *w, uint32_t total) {
    while (w->pos + 1U < total) tw_chr(w, ' ');
    if (w->pos < total) tw_chr(w, '\n');
    w->pos = total;  // text past the end is cut
}
