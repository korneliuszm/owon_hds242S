#include "scrpng.h"

#include <string.h>

#define SCRATCH 1536U
#define CHUNK 80U  // pixels read at a time (160 bytes of stack)

static struct {
    const struct scrpng_hw *hw;
    uint8_t *buf;
    uint32_t t0, inexact, timeouts, lastp;
    unsigned block, lasti;
    bool active, settled, bmp;
} J;

// The scratch area, in the record buffer after the piece
struct scratch {
    uint16_t pal[16];
    struct png_enc enc;
    uint8_t rows[PNG_ROWS_PER_PIECE * PNG_ROW_BYTES];
};
_Static_assert(SCRATCH + 4U + sizeof(struct scratch) <= SCRPNG_BUF_USED, "the scratch fits");
// Word aligned: the record buffer itself may not be
static struct scratch *sc(void) { return (struct scratch *)(void *)(((uintptr_t)J.buf + SCRATCH + 3U) & ~(uintptr_t)3U); }

static unsigned rgb_of(uint16_t c, int k) {  // 8-bit component K of an RGB565 value
    return k == 0 ? (unsigned)((c >> 11) << 3 | c >> 13) : k == 1 ? (unsigned)((c >> 5 & 0x3FU) << 2 | (c >> 9 & 3U))
                                                                  : (unsigned)((c & 0x1FU) << 3 | (c >> 2 & 7U));
}

// The colour index of a pixel: an exact match, else the nearest (counted)
static unsigned index_of(uint16_t p) {
    if (p == J.lastp) return J.lasti;
    const uint16_t *pal = sc()->pal;
    unsigned best = 0;
    uint32_t bd = 0xFFFFFFFFU;
    for (unsigned i = 0; i < 16U; i++) {
        if (pal[i] == p) {
            best = i;
            bd = 0;
            break;
        }
    }
    if (bd) {
        for (unsigned i = 0; i < 16U; i++) {
            uint32_t d = 0;
            for (int k = 0; k < 3; k++) {
                int e = (int)rgb_of(p, k) - (int)rgb_of(pal[i], k);
                d += (uint32_t)(e * e);
            }
            if (d < bd) bd = d, best = i;
        }
    }
    J.lastp = p;
    J.lasti = best;
    return best;
}

void scrpng_start(const struct scrpng_hw *hw, uint8_t *buf, const uint16_t *pal13, uint16_t pal_cd, uint32_t now_ms) {
    memset(&J, 0, sizeof J);
    J.hw = hw;
    J.buf = buf;
    J.lastp = 0x10000U;  // no cached pixel
    struct scratch *s = sc();
    s->pal[0] = 0x0000;
    s->pal[1] = 0xFFFF;
    for (unsigned i = 0; i < 13U; i++) s->pal[2U + i] = pal13[i];
    s->pal[15] = pal_cd;
    png_init(&s->enc, s->pal);
    J.t0 = now_ms;
    J.active = true;
    hw->begin();
}

void scrpng_start_bmp(const struct scrpng_hw *hw, uint8_t *buf, const uint16_t *pal13, uint16_t pal_cd, uint32_t now_ms) {
    scrpng_start(hw, buf, pal13, pal_cd, now_ms);
    J.bmp = true;
}

static void put_le(uint8_t *p, uint32_t v, unsigned n) {
    for (unsigned i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8U * i));
}

// BITMAPFILEHEADER, BITMAPINFOHEADER (height negative: rows top-down, in read-back order) and the 16 colours as BGRA
static size_t bmp_header(uint8_t *h, const uint16_t *pal) {
    memset(h, 0, SCRBMP_HEADER);
    h[0] = 'B';
    h[1] = 'M';
    put_le(h + 2, SCRBMP_BYTES, 4);
    put_le(h + 10, SCRBMP_HEADER, 4);
    put_le(h + 14, 40U, 4);
    put_le(h + 18, PNG_W, 4);
    put_le(h + 22, (uint32_t)-(int32_t)PNG_H, 4);
    put_le(h + 26, 1U, 2);
    put_le(h + 28, 4U, 2);
    put_le(h + 34, SCRBMP_BYTES - SCRBMP_HEADER, 4);
    put_le(h + 38, 2835U, 4);  // 72 dpi
    put_le(h + 42, 2835U, 4);
    put_le(h + 46, 16U, 4);
    put_le(h + 50, 16U, 4);
    for (unsigned i = 0; i < 16U; i++) {
        uint8_t *q = h + 54U + 4U * i;
        q[0] = (uint8_t)rgb_of(pal[i], 2);
        q[1] = (uint8_t)rgb_of(pal[i], 1);
        q[2] = (uint8_t)rgb_of(pal[i], 0);
    }
    return SCRBMP_HEADER;
}
_Static_assert(SCRPNG_RESERVE_MAX + SCRBMP_HEADER + PNG_ROWS_PER_PIECE * PNG_ROW_BYTES <= SCRATCH, "a BMP piece fits too");
_Static_assert(PNG_ROW_BYTES % 4U == 0, "BMP rows need no padding");

enum scrpng_r scrpng_step(uint32_t now_ms, size_t reserve, uint8_t **piece, size_t *n) {
    if (!J.active) return SCRPNG_IDLE;
    if (!J.settled) {
        if (now_ms - J.t0 < SCRPNG_SETTLE_MS) return SCRPNG_WAIT;
        J.settled = true;
    }
    struct scratch *s = sc();
    bool ok = J.hw->trigger(J.block);
    if (!ok) J.timeouts++;
    uint16_t px[CHUNK];
    for (unsigned i = 0; i < PNG_ROWS_PER_PIECE * PNG_W; i += CHUNK) {
        if (ok) J.hw->pixels(px, CHUNK);
        else memset(px, 0, sizeof px);
        uint8_t *d = &s->rows[i / 2U];
        for (unsigned k = 0; k < CHUNK; k += 2U) {
            unsigned a = index_of(px[k]), b = index_of(px[k + 1U]);
            if (ok) J.inexact += (uint32_t)(s->pal[a] != px[k]) + (uint32_t)(s->pal[b] != px[k + 1U]);
            d[k / 2U] = (uint8_t)(a << 4 | b);
        }
    }
    uint8_t *out = J.buf + reserve;
    *piece = out;
    if (J.bmp) {  // the indexed rows as they are: the header first
        size_t h = J.block ? 0 : bmp_header(out, s->pal);
        memcpy(out + h, s->rows, sizeof s->rows);
        *n = h + sizeof s->rows;
    } else {
        *n = png_rows(&s->enc, s->rows, PNG_ROWS_PER_PIECE, out);
    }
    J.block++;
    if (J.bmp ? J.block * PNG_ROWS_PER_PIECE >= PNG_H : png_done(&s->enc)) {
        scrpng_stop();
        return SCRPNG_LAST;
    }
    return SCRPNG_PIECE;
}

void scrpng_stop(void) {
    if (!J.active) return;
    J.active = false;
    J.hw->end();
}

bool scrpng_active(void) { return J.active; }
uint32_t scrpng_inexact(void) { return J.inexact; }
uint32_t scrpng_timeouts(void) { return J.timeouts; }
