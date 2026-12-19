// One SCPI reply's bytes in order, for the main image's links (usb_comp.c, uart_scpi.c; the loaders' usb.c keeps its
// own): the text buffer, the binary part (ext, streamed through scpi_out_t.more) and the closing bytes. Hardware-free.
#ifndef REPLY_RD_H
#define REPLY_RD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scpi.h"

struct reply_rd {
    const uint8_t *seg[3];  // the text, the binary part, the closing bytes
    size_t n[3];
    unsigned i;             // the segment being read; 3 when all are out
    size_t off;
    size_t (*more)(const uint8_t *rest, size_t rest_n, const uint8_t **next);  // the binary part's producer, while it has more
};

// What a link sends for OUT as USB does: buf, ext, then '\n' when scpi_execute asked for one after ext
void reply_rd_start(struct reply_rd *r, const scpi_out_t *out);
// Any three pieces (TAIL after the binary part); MORE may be NULL
void reply_rd_set(struct reply_rd *r, const uint8_t *buf, size_t n, const uint8_t *ext, size_t ext_n,
                  size_t (*more)(const uint8_t *, size_t, const uint8_t **), const uint8_t *tail, size_t tail_n);

// Copies up to MAX of the next bytes into DST (none past the binary part's end while it may grow); the count, 0 when
// the reply is out (or waits for reply_rd_fetch)
size_t reply_rd_take(struct reply_rd *r, uint8_t *dst, size_t max);
// The binary part may grow and fewer than AT bytes are left before its end: time for reply_rd_fetch
bool reply_rd_low(const struct reply_rd *r, size_t at);

// Refilling in two steps, so a link can run the producer with interrupts on and apply its result with them off: FETCH
// asks the producer to move the unsent rest of the binary part to its buffer's start and add the next piece (returns the
// new length and sets *NEXT); APPLY takes that, or ends the stream when it returns the rest's length (then it moved nothing).
size_t reply_rd_fetch(const struct reply_rd *r, const uint8_t **next);
void reply_rd_apply(struct reply_rd *r, size_t n, const uint8_t *next);
// The reply was dropped before its end: a streaming producer is told (more(NULL, 0, NULL)) and the reader is left empty
void reply_rd_drop(struct reply_rd *r);

#endif
