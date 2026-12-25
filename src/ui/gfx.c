#include "gfx.h"

#include <string.h>

#ifdef BOARD_HDS242S_V12
bool gfx_lean;
#endif

const uint16_t gfx_palette[13] = GFX_PALETTE_STANDARD;

// fb holds screen rows band_y0 .. band_y0 + band_rows - 1 (all of them for a full frame); lim is that band, and
// every clip lies inside it, so nothing is drawn outside fb
static uint8_t *fb;
static int band_y0, band_rows = GFX_H;
static gfx_rect_t lim = {0, 0, GFX_W - 1, GFX_H - 1};
static gfx_rect_t clip = {0, 0, GFX_W - 1, GFX_H - 1};
static uint8_t dirty[(GFX_H + 7) / 8];

// Timing of the outermost call into clear, fill (lines and rectangles too) and text, for the draw log line
enum { PROF_CLEAR, PROF_FILL, PROF_TEXT };
static uint32_t (*prof_clock)(void);
static uint32_t prof_sum[3];
static bool prof_in;
typedef struct {
    uint32_t t0;
    uint8_t cat;
    bool on;
} prof_t;
// The helpers below are forced inline: -Os would call them per pixel (a frame +14 %, half of it these calls)
static inline __attribute__((always_inline)) prof_t prof_enter(uint8_t cat) {
    prof_t p = {0, cat, false};
    if (prof_clock && !prof_in) {
        prof_in = p.on = true;
        p.t0 = prof_clock();
    }
    return p;
}
static inline __attribute__((always_inline)) void prof_leave(prof_t *p) {
    if (p->on) {
        prof_sum[p->cat] += prof_clock() - p->t0;
        prof_in = false;
    }
}
#define PROF(cat) prof_t prof_ __attribute__((cleanup(prof_leave))) = prof_enter(cat)

void gfx_prof_start(uint32_t (*cycles)(void)) {
    prof_clock = cycles;
    prof_sum[0] = prof_sum[1] = prof_sum[2] = 0;
    prof_in = false;
}
gfx_prof_t gfx_prof_stop(void) {
    prof_clock = 0;
    return (gfx_prof_t){prof_sum[PROF_CLEAR], prof_sum[PROF_FILL], prof_sum[PROF_TEXT]};
}

uint16_t gfx_rgb565(uint8_t value) {
    value &= 0x0F;
    return value == UI_WHITE ? 0xFFFF : value >= UI_BG ? gfx_palette[value - UI_BG] : 0x0000;
}

static inline __attribute__((always_inline)) void mark(int y0, int y1) {
    for (int y = y0; y <= y1; y++) {
        dirty[y >> 3] |= (uint8_t)(1U << (y & 7));
    }
}

void gfx_init(uint8_t *frame) {
    gfx_band(frame, 0, GFX_H);
    gfx_dirty_all();
}

void gfx_band(uint8_t *buf, int y0, int rows) {
    fb = buf;
    band_y0 = y0;
    band_rows = rows;
    lim = (gfx_rect_t){0, (int16_t)y0, GFX_W - 1, (int16_t)(y0 + rows - 1)};
    clip = lim;
}

uint8_t *gfx_frame(void) { return fb; }

void gfx_clip_reset(void) { clip = lim; }

static gfx_rect_t within(int x0, int y0, int x1, int y1) {
    return (gfx_rect_t){(int16_t)(x0 < lim.x0 ? lim.x0 : x0), (int16_t)(y0 < lim.y0 ? lim.y0 : y0),
                        (int16_t)(x1 > lim.x1 ? lim.x1 : x1), (int16_t)(y1 > lim.y1 ? lim.y1 : y1)};
}

void gfx_clip(int x, int y, int w, int h) { clip = within(x, y, x + w - 1, y + h - 1); }

gfx_rect_t gfx_clip_get(void) { return clip; }
void gfx_clip_set(gfx_rect_t r) { clip = within(r.x0, r.y0, r.x1, r.y1); }
bool gfx_rows_visible(int y, int h) { return y <= clip.y1 && y + h > clip.y0; }

static inline __attribute__((always_inline)) uint8_t *at(int x, int y) { return &fb[((y - band_y0) * GFX_W + x) >> 1]; }

typedef uint32_t __attribute__((may_alias, aligned(1))) word_u;  // a word at any byte

static inline __attribute__((always_inline)) void put(int x, int y, uint8_t c) {
    uint8_t *p = at(x, y);
    *p = (x & 1) ? (uint8_t)((*p & 0xF0) | c) : (uint8_t)((*p & 0x0F) | (c << 4));
}

void gfx_clear(uint8_t c) {
    PROF(PROF_CLEAR);
    c &= 0x0F;
    memset(fb, (c << 4) | c, (size_t)band_rows * (GFX_W / 2));
    gfx_dirty_all();
}

void gfx_pixel(int x, int y, uint8_t c) {
    if (x < clip.x0 || x > clip.x1 || y < clip.y0 || y > clip.y1) {
        return;
    }
    put(x, y, c & 0x0F);
    mark(y, y);
}

uint8_t gfx_get(int x, int y) {
    if (x < 0 || y < lim.y0 || x >= GFX_W || y > lim.y1) {
        return 0;
    }
    uint8_t b = *at(x, y);
    return (x & 1) ? (b & 0x0F) : (b >> 4);
}

// One row, already clipped: odd first and even last pixels by nibble, the rest by bytes
static void span(int x0, int x1, int y, uint8_t c) {
    if (x0 & 1) {
        put(x0++, y, c);
    }
    if (x0 <= x1 && !(x1 & 1)) {
        put(x1--, y, c);
    }
    if (x0 < x1) {
        memset(at(x0, y), (c << 4) | c, (size_t)(x1 - x0 + 1) >> 1);
    }
}

void gfx_fill(int x, int y, int w, int h, uint8_t c) {
    PROF(PROF_FILL);
    int x0 = x < clip.x0 ? clip.x0 : x, x1 = x + w - 1 > clip.x1 ? clip.x1 : x + w - 1;
    int y0 = y < clip.y0 ? clip.y0 : y, y1 = y + h - 1 > clip.y1 ? clip.y1 : y + h - 1;
    if (x0 > x1 || y0 > y1) {
        return;
    }
    for (int j = y0; j <= y1; j++) {
        span(x0, x1, j, c & 0x0F);
    }
    mark(y0, y1);
}

void gfx_hline(int x, int y, int w, uint8_t c) { gfx_fill(x, y, w, 1, c); }

void gfx_vline(int x, int y, int h, uint8_t c) {
    PROF(PROF_FILL);
    if (x < clip.x0 || x > clip.x1) {
        return;
    }
    int y0 = y < clip.y0 ? clip.y0 : y, y1 = y + h - 1 > clip.y1 ? clip.y1 : y + h - 1;
    for (int j = y0; j <= y1; j++) {
        put(x, j, c & 0x0F);
    }
    if (y0 <= y1) {
        mark(y0, y1);
    }
}

void gfx_line(int x0, int y0, int x1, int y1, uint8_t c) {
    PROF(PROF_FILL);
    if (y0 == y1) {
        gfx_hline(x0 < x1 ? x0 : x1, y0, (x0 < x1 ? x1 - x0 : x0 - x1) + 1, c);
        return;
    }
    if (x0 == x1) {
        gfx_vline(x0, y0 < y1 ? y0 : y1, (y0 < y1 ? y1 - y0 : y0 - y1) + 1, c);
        return;
    }
    if ((y0 < clip.y0 && y1 < clip.y0) || (y0 > clip.y1 && y1 > clip.y1)) return;  // above or below the clip
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        gfx_pixel(x0, y0, c);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void gfx_rect(int x, int y, int w, int h, uint8_t c) {
    if (w <= 0 || h <= 0) {
        return;
    }
    gfx_hline(x, y, w, c);
    gfx_hline(x, y + h - 1, w, c);
    gfx_vline(x, y + 1, h - 2, c);
    gfx_vline(x + w - 1, y + 1, h - 2, c);
}

void gfx_round_fill(int x, int y, int w, int h, uint8_t c) {
    if (w < 3 || h < 3) {
        gfx_fill(x, y, w, h, c);
        return;
    }
    gfx_fill(x + 1, y, w - 2, 1, c);
    gfx_fill(x, y + 1, w, h - 2, c);
    gfx_fill(x + 1, y + h - 1, w - 2, 1, c);
}

void gfx_hdots(int x, int y, int w, int step, uint8_t c) {
    if (y < clip.y0 || y > clip.y1 || step < 1) return;
    int i = x < clip.x0 ? (clip.x0 - x + step - 1) / step * step : 0, end = x + w - 1 < clip.x1 ? w : clip.x1 - x + 1;
    if (i >= end) return;
    c &= 0x0F;
    if (step == 2) {  // every other pixel is one nibble of each byte: four bytes a word
        int px = x + i, last = px + ((end - 1 - i) & ~1);  // the last dot, not the last column (review 2026-12-04)
        bool hi = !(px & 1);  // pixel 2j is byte j's high nibble
        uint32_t keep = hi ? 0x0F0F0F0FU : 0xF0F0F0F0U, v = (hi ? (uint32_t)c << 4 : c) * 0x01010101U;
        uint8_t *p = at(px, y), *pend = at(last, y);  // the bytes holding the first and the last dot
        for (; p + 3 <= pend; p += 4) *(word_u *)p = (*(word_u *)p & keep) | v;
        for (; p <= pend; p++) *p = (uint8_t)((*p & keep) | v);
        mark(y, y);
        return;
    }
    for (; i < end; i += step) put(x + i, y, c);  // the row and the columns checked once
    mark(y, y);
}

// Glyph index in the font, or -1
static inline __attribute__((always_inline)) int glyph(const gfx_font_t *f, char ch) {
    unsigned u = (unsigned char)ch;
    if (f->chars) {
        for (int i = 0; f->chars[i]; i++) {
            if ((unsigned char)f->chars[i] == u) {
                return i;
            }
        }
        return -1;
    }
    if (u >= 0x20 && u <= 0x7E) {
        return (int)(u - 0x20);
    }
    if (u >= 0x80 && u < 0x80U + f->extra) {
        return (int)(u - 0x80 + 95);
    }
    return -1;
}

int gfx_char_width(char ch, const gfx_font_t *f) {
    int g = glyph(f, ch);
    if (g < 0) {
        g = glyph(f, ' ');
    }
    int w = g < 0 ? f->width : f->widths ? f->widths[g] : f->width;
    return w + f->spacing;
}

int gfx_text_width(const char *s, const gfx_font_t *f) {
    int w = 0;
    for (; *s; s++) {
        w += gfx_char_width(*s, f);
    }
    return w > 0 ? w - f->spacing : 0;
}

// Column k of a font byte (bit 7 - k) as the nibble mask 0xF << 4k: a row's 8 pixels in one table read
#define CN(b, k) ((((b) >> (7 - (k))) & 1U) * (0xFU << (4 * (k))))
#define CE(b) (CN(b, 0) | CN(b, 1) | CN(b, 2) | CN(b, 3) | CN(b, 4) | CN(b, 5) | CN(b, 6) | CN(b, 7))
#define CR4(b) CE(b), CE((b) + 1), CE((b) + 2), CE((b) + 3)
#define CR16(b) CR4(b), CR4((b) + 4), CR4((b) + 8), CR4((b) + 12)
#define CR64(b) CR16(b), CR16((b) + 16), CR16((b) + 32), CR16((b) + 48)
static const uint32_t col_nibbles[256] = {CR64(0), CR64(64), CR64(128), CR64(192)};

// Nibble k of the mask moves to pixel k of the row: pixel 2j is the high nibble of byte j, so swap each byte's nibbles
static inline uint32_t swap_nibbles(uint32_t m) { return (m << 4 & 0xF0F0F0F0U) | (m >> 4 & 0x0F0F0F0FU); }

// One glyph at 1:1, only its rows inside the clip. A row whose columns are all inside the clip and whose word writes
// stay inside fb: each 8 columns are one masked read-modify-write of 4 bytes (5 when x is odd), marked dirty only if
// it drew, as gfx_pixel did. Any other row: gfx_pixel per set bit.
static void glyph_1to1(int x, int y, const uint8_t *b, int gw, const gfx_font_t *f, uint8_t c) {
    int rb = f->row_bytes, h = f->height;
    int r0 = clip.y0 > y ? clip.y0 - y : 0, r1 = clip.y1 < y + h - 1 ? clip.y1 - y : h - 1;
    bool cols_in = x >= clip.x0 && x + gw - 1 <= clip.x1;
    c &= 0x0F;
    uint32_t cc = c * 0x11111111U;
    b += r0 * rb;
    for (int r = r0; r <= r1; r++, b += rb) {
        if (!cols_in || ((y + r - band_y0) * GFX_W + x) / 2 + 4 * rb + 1 > band_rows * (GFX_W / 2)) {
            for (int col = 0; col < gw; col++) {
                if (b[col >> 3] & (0x80U >> (col & 7))) gfx_pixel(x + col, y + r, c);
            }
            continue;
        }
        uint8_t *p = at(x, y + r);
        bool any = false;
        for (int k = 0; k < rb && gw > 8 * k; k++) {
            int n = gw - 8 * k;  // this byte's columns that belong to the glyph
            unsigned v = b[k] & (n >= 8 ? 0xFFU : 0xFF00U >> n & 0xFFU);
            if (!v) continue;
            any = true;
            uint32_t t = col_nibbles[v], m;
            uint8_t *q = p + 4 * k;
            if (x & 1) {
                m = swap_nibbles(t << 4);
                if (t >> 28) q[4] = (uint8_t)((q[4] & 0x0F) | c << 4);  // column 7 lands in the next byte
            } else {
                m = swap_nibbles(t);
            }
            *(word_u *)q = (*(word_u *)q & ~m) | (cc & m);
        }
        if (any) dirty[(y + r) >> 3] |= (uint8_t)(1U << ((y + r) & 7));
    }
}

// Scaled: a run of set columns is one block (the blocks of neighbouring columns touch), so one fill. B starts at row TOP
static void glyph_zoom(int x, int y, const uint8_t *b, int gw, const gfx_font_t *f, uint8_t c, int top, int xn, int xd,
                       int yn, int yd) {
#ifdef FLASH_FOR_LOADER
    for (int r = 0; r < f->height; r++, b += f->row_bytes) {
        int y0 = (top + r) * yn / yd, y1 = (top + r + 1) * yn / yd;
#else
    const uint8_t *of = b;  // with classes: the glyph's part of the map, and equal rows in a run are one block too
    for (int r = 0, end; r < f->height; r = end) {
        end = r + 1;
        if (f->classes) {
            unsigned row = of[f->map[r]];
            while (end < f->height && of[f->map[end]] == row) end++;
            b = &f->bits[row * f->row_bytes];
        } else {
            b = &of[r * f->row_bytes];
        }
        int y0 = (top + r) * yn / yd, y1 = (top + end) * yn / yd;
#endif
        if (y + y1 <= clip.y0 || y + y0 > clip.y1) continue;  // this row's block lies outside the clip (band)
        for (int col = 0; col < gw;) {
            if (!(b[col >> 3] & (0x80U >> (col & 7)))) {
                col++;
                continue;
            }
            int a = col;
            while (col < gw && (b[col >> 3] & (0x80U >> (col & 7)))) col++;
            int x0 = a * xn / xd, x1 = col * xn / xd;
            gfx_fill(x + x0, y + y0, x1 - x0, y1 - y0, c);
        }
    }
}

// Glyph G (GW wide) of a font stored without blank rows (place): its first ink row's bits; OWN takes its height and row
// bytes, *TOP the row it starts at. Any other font: as it is
static const uint8_t *glyph_place(const gfx_font_t *f, int g, int gw, gfx_font_t *own, int *top) {
#ifndef FLASH_FOR_LOADER
    if (f->place) {
        unsigned at = GFX_PLACE_AT(f->place[g]), n = GFX_PLACE_AT(f->place[g + 1]) - at;
        *top = (int)GFX_PLACE_TOP(f->place[g]);
        own->row_bytes = (uint8_t)((gw + 7) >> 3);
        own->height = (uint8_t)(n ? n / own->row_bytes : 0);  // a blank glyph may be 0 wide
        return &f->bits[at];
    }
#else
    (void)gw, (void)own;
#endif
    *top = 0;
    return &f->bits[(unsigned)g * f->height * f->row_bytes];
}

int gfx_text_zoom_xy(int x, int y, const char *s, const gfx_font_t *f, uint8_t c, int xn, int xd, int yn, int yd) {
    PROF(PROF_TEXT);
    bool rows_in = y <= clip.y1 && y + f->height * yn / yd > clip.y0;  // a line outside the clip only advances
#ifndef FLASH_FOR_LOADER
    gfx_font_t own = *f;
#endif
    for (; *s; s++) {
        int g = rows_in ? glyph(f, *s) : -1;
        if (g >= 0) {
#ifdef FLASH_FOR_LOADER
            const uint8_t *b = &f->bits[(unsigned)g * f->height * f->row_bytes];
            int gw = f->widths ? f->widths[g] : f->width;
            if (xn == xd && yn == yd) glyph_1to1(x, y, b, gw, f, c);
            else glyph_zoom(x, y, b, gw, f, c, 0, xn, xd, yn, yd);
#else
            int gw = f->widths ? f->widths[g] : f->width, top = 0;
            const uint8_t *b = f->classes ? &f->map[f->height + g * f->classes] : glyph_place(f, g, gw, &own, &top);
            if (xn == xd && yn == yd && !f->classes) glyph_1to1(x, y + top, b, gw, &own, c);
            else glyph_zoom(x, y, b, gw, &own, c, top, xn, xd, yn, yd);
#endif
        }
        x += gfx_char_width(*s, f) * xn / xd;
    }
    return x;
}

// The glyph's outline: every pixel within one of a set one, as a bitmap 2 wider and 2 taller, drawn at (x-1, y-1)
#define HALO_ROWS 24
int gfx_text_halo(int x, int y, const char *s, const gfx_font_t *f, uint8_t c, uint8_t halo) {
    if (f->height + 2 > HALO_ROWS || f->row_bytes > 2) return gfx_text(x, y, s, f, c);  // big fonts: no halo
    bool rows_in = y - 1 <= clip.y1 && y + f->height + 1 > clip.y0;
    gfx_font_t own = *f, of = *f;
    for (; *s; s++) {
        int g = rows_in ? glyph(f, *s) : -1;
        if (g >= 0) {
            int gw = f->widths ? f->widths[g] : f->width, top;
            const uint8_t *b = glyph_place(f, g, gw, &own, &top);
            of.height = (uint8_t)(own.height + 2);
            of.row_bytes = (uint8_t)(own.row_bytes + 1);  // 2 or 3 bytes cover the outline's gw + 2 columns
            int ob_rb = of.row_bytes, rows = of.height, rb = own.row_bytes;
            uint32_t h[HALO_ROWS];
            uint8_t ob[HALO_ROWS * 3];
            h[0] = h[1] = 0;
            for (int r = 0; r < own.height; r++) {
                uint32_t v = 0;
                for (int k = 0; k < rb; k++) v |= (uint32_t)b[r * rb + k] << (24 - 8 * k);
                uint32_t d = v | v >> 1 | v >> 2;  // the glyph moved one column right, then one either side
                h[r] |= d, h[r + 1] |= d, h[r + 2] = d;
            }
            for (int r = 0; r < rows; r++) {
                for (int k = 0; k < ob_rb; k++) ob[r * ob_rb + k] = (uint8_t)(h[r] >> (24 - 8 * k));
            }
            glyph_1to1(x - 1, y + top - 1, ob, gw + 2, &of, halo);
            glyph_1to1(x, y + top, b, gw, &own, c);
        }
        x += gfx_char_width(*s, f);
    }
    return x;
}

int gfx_text_zoom(int x, int y, const char *s, const gfx_font_t *f, uint8_t c, int num, int den) {
    return gfx_text_zoom_xy(x, y, s, f, c, num, den, num, den);
}

int gfx_text_scaled(int x, int y, const char *s, const gfx_font_t *f, uint8_t c, int scale) {
    return gfx_text_zoom(x, y, s, f, c, scale, 1);
}

int gfx_text(int x, int y, const char *s, const gfx_font_t *f, uint8_t c) {
    return gfx_text_scaled(x, y, s, f, c, 1);
}

#ifndef FLASH_FOR_LOADER
int gfx_text_top(int y, int h, const gfx_font_t *f) {
    int cap = f->ascent - 1;  // the text fonts' tallest ink ($, brackets) is 1 row above the capitals
    return y + (h - cap) / 2 - 1;
}
#endif

int gfx_text_box(int x, int y, int w, int h, const char *s, const gfx_font_t *f, uint8_t c, int align) {
    int tw = gfx_text_width(s, f);
    int tx = align == GFX_CENTRE ? x + (w - tw) / 2 : align == GFX_RIGHT ? x + w - tw : x;
    if (tw > w) {
        tx = x;  // too long: keep the start, cut the end
    }
    gfx_rect_t old = clip;
#ifdef FLASH_FOR_LOADER  // the loader's code exactly as before: its bytes stay as they are
    int cx0 = x > old.x0 ? x : old.x0, cy0 = y > old.y0 ? y : old.y0;
    int cx1 = x + w - 1 < old.x1 ? x + w - 1 : old.x1, cy1 = y + h - 1 < old.y1 ? y + h - 1 : old.y1;
    clip = (gfx_rect_t){(int16_t)cx0, (int16_t)cy0, (int16_t)cx1, (int16_t)cy1};
    int end = 0;
    if (cx0 <= cx1 && cy0 <= cy1) {
        end = gfx_text(tx, y + (h - f->height) / 2, s, f, c);
    }
    clip = old;
    return end;
#else  // the capitals centred; the clip grows to keep descenders below a tight box
    int ty = gfx_text_top(y, h, f), top = ty < y ? ty : y, bot = ty + f->height > y + h ? ty + f->height : y + h;
    int cx0 = x > old.x0 ? x : old.x0, cy0 = top > old.y0 ? top : old.y0;
    int cx1 = x + w - 1 < old.x1 ? x + w - 1 : old.x1, cy1 = bot - 1 < old.y1 ? bot - 1 : old.y1;
    clip = (gfx_rect_t){(int16_t)cx0, (int16_t)cy0, (int16_t)cx1, (int16_t)cy1};
    int end = 0;
    if (cx0 <= cx1 && cy0 <= cy1) {
        end = gfx_text(tx, ty, s, f, c);
    }
    clip = old;
    return end;
#endif
}

bool gfx_row_dirty(int y) {
    return y >= 0 && y < GFX_H && (dirty[y >> 3] & (1U << (y & 7)));
}

bool gfx_dirty_span(int *first, int *last) {
    int a = -1, b = -1;
    for (int y = 0; y < GFX_H; y++) {
        if (gfx_row_dirty(y)) {
            if (a < 0) {
                a = y;
            }
            b = y;
        }
    }
    if (first) {
        *first = a;
    }
    if (last) {
        *last = b;
    }
    return a >= 0;
}

void gfx_dirty_clear(void) { memset(dirty, 0, sizeof dirty); }
void gfx_dirty_all(void) { memset(dirty, 0xFF, sizeof dirty); }

uint64_t gfx_view_hash(const void *view, size_t n) {
    const uint8_t *p = view;
    uint64_t h = 0xCBF29CE484222325ULL;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ULL;
    return h;
}
