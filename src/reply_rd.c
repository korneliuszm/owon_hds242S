#include "reply_rd.h"

#include <string.h>

static const uint8_t newline = '\n';

void reply_rd_set(struct reply_rd *r, const uint8_t *buf, size_t n, const uint8_t *ext, size_t ext_n,
                  size_t (*more)(const uint8_t *, size_t, const uint8_t **), const uint8_t *tail, size_t tail_n) {
    r->seg[0] = buf;
    r->n[0] = buf ? n : 0;
    r->seg[1] = ext;
    r->n[1] = ext ? ext_n : 0;
    r->seg[2] = tail;
    r->n[2] = tail ? tail_n : 0;
    r->i = 0;
    r->off = 0;
    r->more = more;
}

void reply_rd_start(struct reply_rd *r, const scpi_out_t *out) {
    reply_rd_set(r, (const uint8_t *)out->buf, out->len, out->ext, out->ext_len, out->more, &newline,
                 out->tail_nl ? 1U : 0U);
}

static size_t before_end(const struct reply_rd *r) {  // bytes left up to the binary part's end (i <= 1)
    return r->i == 0 ? r->n[0] - r->off + r->n[1] : r->n[1] - r->off;
}

bool reply_rd_low(const struct reply_rd *r, size_t at) { return r->more && r->i <= 1 && before_end(r) < at; }

size_t reply_rd_take(struct reply_rd *r, uint8_t *dst, size_t max) {
    size_t got = 0;
    while (got < max && r->i < 3) {
        size_t avail = r->n[r->i] - r->off;
        if (avail == 0) {
            if (r->i == 1 && r->more) break;  // the producer may add more: wait for a fetch
            r->i++;
            r->off = 0;
            continue;
        }
        size_t k = avail < max - got ? avail : max - got;
        memcpy(dst + got, r->seg[r->i] + r->off, k);
        got += k;
        r->off += k;
    }
    return got;
}

size_t reply_rd_fetch(const struct reply_rd *r, const uint8_t **next) {
    size_t off = r->i == 1 ? r->off : 0, rest_n = r->i > 1 ? 0 : r->n[1] - off;
    *next = r->seg[1];
    return r->more(rest_n ? r->seg[1] + off : NULL, rest_n, next);
}

void reply_rd_apply(struct reply_rd *r, size_t n, const uint8_t *next) {
    size_t rest_n = r->i > 1 ? 0 : r->n[1] - (r->i == 1 ? r->off : 0);
    if (n == rest_n) {
        r->more = NULL;
    } else {
        r->seg[1] = next;
        r->n[1] = n;
        if (r->i == 1) r->off = 0;
    }
}

void reply_rd_drop(struct reply_rd *r) {
    if (r->more) r->more(NULL, 0, NULL);
    memset(r, 0, sizeof *r);
    r->i = 3;
}
