#include "log.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "board.h"

#define RING_SIZE 2048U  // power of two; at 115200 a full dump takes about 180 ms
#define LINE_MAX 120U

// Main context only (log_printf, log_take, the dump): the USART0 side is uart_scpi.c and uart_link.c
static char ring[RING_SIZE];
static uint32_t head, tail;  // free-running
static uint32_t dropped;     // lines lost to a full ring
static uint32_t reported;    // of those, the ones a dump or log_take has told the reader about
static uint32_t dump_start, dump_end;

// --- formatter ---------------------------------------------------------------------------------------------

struct out {
    char *p;
    size_t n, cap;
};

static void put(struct out *o, char c) {
    if ((unsigned char)c < 0x20 || (unsigned char)c >= 0x7F) c = '.';  // one printable line per call
    if (o->n < o->cap) o->p[o->n++] = c;
}

static void field(struct out *o, const char *s, int len, int width, bool left, char fill) {
    for (int i = len; !left && i < width; i++) put(o, fill);
    for (int i = 0; i < len; i++) put(o, s[i]);
    for (int i = len; left && i < width; i++) put(o, ' ');
}

static void number(struct out *o, uint32_t v, uint32_t base, bool upper, bool neg, int width, bool left,
                   char fill) {
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char tmp[12], s[12];
    int n = 0;
    do {
        tmp[n++] = digits[v % base];
        v /= base;
    } while (v);
    if (neg && fill == '0') {  // the sign goes before zero padding
        put(o, '-');
        width--;
    } else if (neg) {
        tmp[n++] = '-';
    }
    for (int i = 0; i < n; i++) s[i] = tmp[n - 1 - i];
    field(o, s, n, width, left, fill);
}

static size_t format(char *buf, size_t cap, const char *f, va_list ap) {
    struct out o = {buf, 0, cap};
    for (; *f; f++) {
        if (*f != '%') {
            put(&o, *f);
            continue;
        }
        bool left = false, is_long = false;
        char fill = ' ';
        int width = 0;
        for (f++; *f == '-' || *f == '0'; f++) {
            if (*f == '-') left = true;
            else fill = '0';
        }
        if (left) fill = ' ';
        for (; *f >= '0' && *f <= '9'; f++) width = width * 10 + (*f - '0');
        for (; *f == 'l'; f++) is_long = true;
        switch (*f) {
            case 'd':
            case 'i': {
                int32_t v = is_long ? (int32_t)va_arg(ap, long) : va_arg(ap, int);
                number(&o, v < 0 ? 0U - (uint32_t)v : (uint32_t)v, 10, false, v < 0, width, left, fill);
                break;
            }
            case 'u':
            case 'x':
            case 'X': {
                uint32_t v = is_long ? (uint32_t)va_arg(ap, unsigned long) : va_arg(ap, unsigned);
                number(&o, v, *f == 'u' ? 10 : 16, *f == 'X', false, width, left, fill);
                break;
            }
            case 's': {
                const char *s = va_arg(ap, const char *);
                if (!s) s = "(null)";
                field(&o, s, (int)strlen(s), width, left, ' ');
                break;
            }
            case 'c': {
                char c = (char)va_arg(ap, int);
                field(&o, &c, 1, width, left, ' ');
                break;
            }
            case '\0':
                return o.n;
            default:  // '%' and anything unsupported
                put(&o, *f);
                break;
        }
    }
    return o.n;
}

static size_t format_to(char *buf, size_t cap, const char *f, ...) __attribute__((format(printf, 3, 4)));
static size_t format_to(char *buf, size_t cap, const char *f, ...) {
    va_list ap;
    va_start(ap, f);
    size_t n = format(buf, cap, f, ap);
    va_end(ap);
    return n;
}

// --- buffer ------------------------------------------------------------------------------------------------

void log_printf(const char *fmt, ...) {
    char line[LINE_MAX + 2];
    size_t n = format_to(line, LINE_MAX, "%lu ", (unsigned long)board_millis());
    va_list ap;
    va_start(ap, fmt);
    n += format(line + n, LINE_MAX - n, fmt, ap);
    va_end(ap);
    line[n++] = '\r';
    line[n++] = '\n';
    if (RING_SIZE - (head - tail) < n) {
        dropped++;
        return;
    }
    for (size_t i = 0; i < n; i++) ring[(head + i) & (RING_SIZE - 1U)] = line[i];
    head += n;
}

size_t log_take(char *dst, size_t cap, uint32_t *lost) {
    size_t n = 0;
    while (n < cap && tail != head) dst[n++] = ring[tail++ & (RING_SIZE - 1U)];
    *lost = dropped - reported;
    reported = dropped;
    return n;
}

void log_dump_begin(void) {
    dump_start = tail;
    dump_end = head;  // lines logged while it goes out wait for the next dump
}

size_t log_dump_read(uint8_t *dst, size_t cap) {
    size_t n = 0;
    while (n < cap && tail != dump_end) dst[n++] = (uint8_t)ring[tail++ & (RING_SIZE - 1U)];
    return n;
}

size_t log_dump_trailer(char *dst, size_t cap) {
    size_t n = format_to(dst, cap, "LOG END %lu %lu", (unsigned long)(dump_end - dump_start),
                         (unsigned long)(dropped - reported));
    reported = dropped;
    return n;
}


void log_view(struct log_view *v) {
    v->to = head;
    v->from = head > RING_SIZE ? head - RING_SIZE : 0;
    if (v->from) {  // the oldest line is cut: start at the next one
        while (v->from < v->to && ring[v->from & (RING_SIZE - 1U)] != '\n') v->from++;
        if (v->from < v->to) v->from++;
    }
}

uint32_t log_view_read(const struct log_view *v, uint32_t off, uint8_t *dst, uint32_t n) {
    uint32_t len = v->to - v->from, k = 0;
    if (off >= len) return 0;
    if (n > len - off) n = len - off;
    for (; k < n; k++) {
        uint32_t at = v->from + off + k;
        dst[k] = head - at > RING_SIZE ? (uint8_t)' ' : (uint8_t)ring[at & (RING_SIZE - 1U)];
    }
    return n;
}
