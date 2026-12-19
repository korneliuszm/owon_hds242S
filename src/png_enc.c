#include "png_enc.h"

#include <string.h>

#include "crc32.h"

#define ROW (PNG_ROW_BYTES + 1U)  // a scanline: filter byte 0 and the pixels

// The deflate bits go out LSB first; COUNT only adds up the size of a row (P NULL: nothing is written)
struct bw {
    uint8_t *p;
    uint32_t acc, count;
    unsigned n;
};

static void put(struct bw *w, uint32_t v, unsigned nb) {
    w->count += nb;
    if (!w->p) {
        w->n = (w->n + nb) & 7U;
        return;
    }
    w->acc |= v << w->n;
    w->n += nb;
    while (w->n >= 8U) {
        *w->p++ = (uint8_t)w->acc;
        w->acc >>= 8;
        w->n -= 8U;
    }
}

// A literal/length symbol in the fixed code (RFC 1951 3.2.6): Huffman codes go out from their top bit
static void sym(struct bw *w, unsigned s) {
    unsigned code, len, r = 0;
    if (s < 144U) code = 0x30U + s, len = 8;
    else if (s < 256U) code = 0x190U + s - 144U, len = 9;
    else if (s < 280U) code = s - 256U, len = 7;
    else code = 0xC0U + s - 280U, len = 8;
    for (unsigned i = 0; i < len; i++) r = r << 1 | (code >> i & 1U);
    put(w, r, len);
}

static const uint16_t lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};

// A match: distance 1 (code 0) or one scanline back (161: code 14, 6 extra bits holding 161 - 129; both codes read
// the same from either end)
static void match(struct bw *w, unsigned len, unsigned dist) {
    unsigned i = 28;
    while (lbase[i] > len) i--;
    sym(w, 257U + i);
    if (lext[i]) put(w, len - lbase[i], lext[i]);
    if (dist == 1U) {
        put(w, 0, 5);
    } else {
        put(w, 14, 5);
        put(w, ROW - 129U, 6);
    }
}

// Greedy: at each byte the longer of a run (distance 1) and a copy of the row above, else a literal
static void tokens(struct bw *w, const uint8_t *cur, const uint8_t *prev, int have_prev) {
    unsigned j = 0;
    while (j < ROW) {
        unsigned len = 0, dist = 0, l = 0;
        if (have_prev) {
            while (j + l < ROW && cur[j + l] == prev[j + l]) l++;
            if (l >= 3U) len = l, dist = ROW;
        }
        if (j) {
            l = 0;
            while (j + l < ROW && cur[j + l] == cur[j - 1U]) l++;
            if (l >= 3U && l > len) len = l, dist = 1;
        }
        if (len) {
            match(w, len, dist);
            j += len;
        } else {
            sym(w, cur[j++]);
        }
    }
}

// One row as its own deflate block: fixed Huffman, or stored when that is smaller (noise)
static void row_block(struct png_enc *e, struct bw *w, int final) {
    struct bw d = {NULL, 0, 0, w->n};
    put(&d, 0, 3);
    tokens(&d, e->cur, e->prev, e->row > 0);
    sym(&d, 256);
    unsigned pad = (8U - ((w->n + 3U) & 7U)) & 7U;
    if (d.count < 3U + pad + 32U + ROW * 8U) {
        put(w, (uint32_t)final | 2U, 3);
        tokens(w, e->cur, e->prev, e->row > 0);
        sym(w, 256);
    } else {
        put(w, (uint32_t)final, 3);
        put(w, 0, pad);
        put(w, ROW, 16);
        put(w, ~ROW & 0xFFFFU, 16);
        for (unsigned i = 0; i < ROW; i++) put(w, e->cur[i], 8);
    }
}

static void be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

// A chunk whose type and data are already at P + 4: length in front, CRC behind; returns the end
static uint8_t *chunk_end(uint8_t *p, size_t len) {
    be32(p, (uint32_t)len);
    be32(p + 8U + len, crc32(0, p + 4, len + 4U));
    return p + 12U + len;
}

static uint8_t *head(uint8_t *p, const struct png_enc *e) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    memcpy(p, sig, 8);
    p += 8;
    memcpy(p + 4, "IHDR", 4);
    be32(p + 8, PNG_W);
    be32(p + 12, PNG_H);
    p[16] = 4;  // bit depth
    p[17] = 3;  // indexed colour
    p[18] = p[19] = p[20] = 0;
    p = chunk_end(p, 13);
    memcpy(p + 4, "PLTE", 4);
    for (unsigned i = 0; i < 16U; i++) {  // RGB565 widened as screenpng.py does, so a shot matches the old read-back PNG
        unsigned c = e->pal[i];
        p[8 + 3 * i] = (uint8_t)((c >> 11) << 3 | c >> 13);
        p[9 + 3 * i] = (uint8_t)((c >> 5 & 0x3FU) << 2 | (c >> 9 & 3U));
        p[10 + 3 * i] = (uint8_t)((c & 0x1FU) << 3 | (c >> 2 & 7U));
    }
    return chunk_end(p, 48);
}

void png_init(struct png_enc *e, const uint16_t *pal16) {
    memset(e, 0, sizeof *e);
    e->pal = pal16;
    e->adler_a = 1;
}

int png_done(const struct png_enc *e) { return e->row >= PNG_H; }

size_t png_rows(struct png_enc *e, const uint8_t *rows, unsigned nrows, uint8_t *out) {
    uint8_t *p = out;
    if (e->row == 0) p = head(p, e);
    uint8_t *idat = p;
    memcpy(idat + 4, "IDAT", 4);
    p += 8;
    uint8_t *data = p;
    if (e->row == 0) {  // zlib header: deflate, 32 KB window, no preset dictionary
        *p++ = 0x78;
        *p++ = 0x01;
    }
    struct bw w = {p, e->acc, 0, e->nacc};
    for (unsigned r = 0; r < nrows && e->row < PNG_H; r++, rows += PNG_ROW_BYTES) {
        e->cur[0] = 0;
        memcpy(e->cur + 1, rows, PNG_ROW_BYTES);
        row_block(e, &w, e->row == PNG_H - 1U);
        for (unsigned i = 0; i < ROW; i++) {
            e->adler_a = (e->adler_a + e->cur[i]) % 65521U;
            e->adler_b = (e->adler_b + e->adler_a) % 65521U;
        }
        memcpy(e->prev, e->cur, ROW);
        e->row++;
    }
    e->acc = w.acc;
    e->nacc = (uint8_t)w.n;
    p = w.p;
    if (png_done(e)) {
        if (w.n) *p++ = (uint8_t)w.acc;  // the last byte, its spare bits zero
        be32(p, e->adler_b << 16 | e->adler_a);
        p += 4;
    }
    p = chunk_end(idat, (size_t)(p - data));
    if (png_done(e)) {
        be32(p, 0);
        memcpy(p + 4, "IEND", 4);
        p = chunk_end(p, 0);
    }
    return (size_t)(p - out);
}
