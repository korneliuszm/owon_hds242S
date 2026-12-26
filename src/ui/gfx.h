// UI drawing on the 4-bpp frame lcd_flush() sends: 320x240, two pixels per byte, even column in the high nibble.
// Hardware-free: the caller hands over the frame buffer (lcd's, or a host buffer in the preview and tests).
#ifndef UI_GFX_H
#define UI_GFX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GFX_W 320
#define GFX_H 240
#define GFX_FRAME_BYTES (GFX_W * GFX_H / 2)

// Pixel values. 0 shows the FPGA layer (graticule, traces), 1 and 2 are fixed, 3-15 are palette regs C0-CC.
// The FPGA colours its own layer from C2 (CH1 trace), C7 (grid) and likely C3 (CH2 trace): those keep stock's.
enum {
    UI_CLEAR = 0,   // transparent: the FPGA's layer, black where it draws nothing
    UI_WHITE = 1,   // fixed FFFF
    UI_BLACK = 2,   // fixed 0000
    UI_BG = 3,      // C0: bars and screen background
    UI_PANEL = 4,   // C1: menu and panel surface
    UI_CH1 = 5,     // C2: channel 1, stock's yellow, also the FPGA's CH1 trace
    UI_CH2 = 6,     // C3: channel 2, stock's light blue (likely the FPGA's CH2 trace)
    UI_SELECT = 7,  // C4: selected row, live key fill
    UI_TEXT = 8,    // C5: normal text
    UI_MUTED = 9,   // C6: labels, secondary text
    UI_FRAME = 10,  // C7: borders, separators, inert key frames; stock's grey, also the FPGA's grid
    UI_ACCENT = 11, // C8: focus: titles, selected value, cursor digit; also the generator
    UI_GREEN = 12,  // C9: RUN, ON, OK
    UI_RED = 13,    // CA: STOP, errors, current-mode warning
    UI_VIOLET = 14, // CB: math, reference
    UI_PINK = 15,   // CC: cursors
};

// RGB565 for regs C0-CC (pixel values 3-15), written by the application (lcd_palette). The standard scheme, chosen for
// the UI (docs/internals.md "UI toolkit"); C2, C3 and C7 are stock's, as the FPGA layer uses them. The main image
// sends scheme.h's live copy instead (Settings > System > Colours); the loader and the previews use this one.
#define GFX_PALETTE_STANDARD                                                     \
    {0x0884, 0x1927, 0xFF20, 0x6E3E, 0x228F, 0xE75E, 0x8CD6,                     \
     0x4A69, 0xFC87, 0x4EF0, 0xEA28, 0xA45F, 0xF396}
extern const uint16_t gfx_palette[13];
// Reg CD: no pixel value reaches it, but the FPGA draws the grid's dots in it (stock's value)
#define GFX_PALETTE_CD 0x9CD3U
// RGB565 of a pixel value as the panel shows it; 0 gives black (no FPGA layer known here)
uint16_t gfx_rgb565(uint8_t value);

typedef struct {
    uint8_t height;         // rows per glyph
    uint8_t width;          // cell width (monospace) or widest glyph
    uint8_t row_bytes;      // bytes per glyph row, MSB is the leftmost pixel
    uint8_t spacing;        // columns added after each glyph
    uint8_t ascent;         // baseline row from the top
    uint8_t extra;          // glyphs after 0x20-0x7E, coded 0x80 upwards (chars == NULL)
    uint8_t classes;        // if set: a font without its repeats (font_large), glyph rows found through map
    const char *chars;      // if set: the only characters, glyph i is chars[i]
    const uint8_t *widths;  // if set: per-glyph advance (before spacing)
    const uint8_t *bits;    // glyph g starts at g * height * row_bytes; with classes: each different row once
#ifndef FLASH_FOR_LOADER    // the loaders' bytes stay as they are
    const uint8_t *map;     // with classes: each row's class k (height bytes), then per glyph its row of bits for each k
    const uint16_t *place;  // if set: no blank rows above or below the ink, (width + 7) / 8 bytes a row; glyph g is
                            // bits[GFX_PLACE_AT(place[g])] up to place[g + 1]'s, its first row GFX_PLACE_TOP(place[g])
#endif
} gfx_font_t;
#define GFX_PLACE_AT(p) ((p) & 0x7FFU)
#define GFX_PLACE_TOP(p) ((p) >> 11)

typedef struct {
    int16_t x0, y0, x1, y1;  // inclusive
} gfx_rect_t;

void gfx_init(uint8_t *frame);  // frame of GFX_FRAME_BYTES; clip reset, all rows dirty
// Draw into a band instead: BUF holds screen rows Y0 .. Y0 + ROWS - 1 (ROWS * GFX_W / 2 bytes). Coordinates stay the
// screen's; the clip is reset to the band and every later clip is cut to it. A whole frame is one band of GFX_H rows.
void gfx_band(uint8_t *buf, int y0, int rows);
// A frame painted again with less on it: frame.c sets it while the full one would overflow the HDS242S V12 FPGA's
// frame store; screens leave out what they can (scope_screen.c: the strips, the references, a menu under a box)
#ifdef BOARD_HDS242S_V12
extern bool gfx_lean;
#else
#define gfx_lean false  // the HDS25S's FPGA has no such limit
#endif
uint8_t *gfx_frame(void);  // the buffer drawn into (the band's, after gfx_band)

void gfx_clip(int x, int y, int w, int h);  // intersected with the screen (the band)
void gfx_clip_reset(void);
gfx_rect_t gfx_clip_get(void);
void gfx_clip_set(gfx_rect_t r);            // restore one from gfx_clip_get()
bool gfx_rows_visible(int y, int h);         // whether rows y .. y+h-1 meet the clip: a paint may skip them (bands)

void gfx_clear(uint8_t c);  // the band
void gfx_pixel(int x, int y, uint8_t c);
uint8_t gfx_get(int x, int y);  // 0 outside the screen (the band)
void gfx_hline(int x, int y, int w, uint8_t c);
void gfx_vline(int x, int y, int h, uint8_t c);
void gfx_line(int x0, int y0, int x1, int y1, uint8_t c);
void gfx_rect(int x, int y, int w, int h, uint8_t c);
void gfx_fill(int x, int y, int w, int h, uint8_t c);
void gfx_round_fill(int x, int y, int w, int h, uint8_t c);  // corners cut by one pixel
void gfx_hdots(int x, int y, int w, int step, uint8_t c);    // dotted line, one pixel every STEP

// Text. Glyph pixels only: the background stays (fill first). Returns the x after the text.
int gfx_text(int x, int y, const char *s, const gfx_font_t *f, uint8_t c);
int gfx_text_scaled(int x, int y, const char *s, const gfx_font_t *f, uint8_t c, int scale);
// num/den times (e.g. 3/2), nearest pixel; each character advances by its width * num / den
int gfx_text_zoom(int x, int y, const char *s, const gfx_font_t *f, uint8_t c, int num, int den);
int gfx_text_zoom_xy(int x, int y, const char *s, const gfx_font_t *f, uint8_t c, int xn, int xd, int yn, int yd);
int gfx_text_width(const char *s, const gfx_font_t *f);
// Over a 1 px outline. Unused since 2026-12-25 and not linked: take it out with the next LOADER_VERSION (the loaders' bytes change)
int gfx_text_halo(int x, int y, const char *s, const gfx_font_t *f, uint8_t c, uint8_t halo);
int gfx_char_width(char ch, const gfx_font_t *f);
enum { GFX_LEFT, GFX_CENTRE, GFX_RIGHT };
// Text aligned in the box x..x+w, centred vertically in h; clipped to the box
int gfx_text_box(int x, int y, int w, int h, const char *s, const gfx_font_t *f, uint8_t c, int align);
// The row to draw F's text at so its capitals sit in the middle of rows Y..Y+H-1 (main image and host only)
int gfx_text_top(int y, int h, const gfx_font_t *f);

// Dirty rows (screen rows) since the last gfx_dirty_clear(); every frame is still sent whole
bool gfx_row_dirty(int y);
bool gfx_dirty_span(int *first, int *last);  // false if nothing changed
void gfx_dirty_clear(void);
void gfx_dirty_all(void);

// Timing of a frame's drawing (the main image and the host build, not the loaders): between gfx_prof_start(cycles)
// and gfx_prof_stop() the cycles of the outermost calls into gfx_clear, the fills and lines, and the text add up
typedef struct {
    uint32_t clear, fill, text;
} gfx_prof_t;
void gfx_prof_start(uint32_t (*cycles)(void));
gfx_prof_t gfx_prof_stop(void);

// FNV-1a 64 of a view struct: screens keep this of the last drawn view instead of a copy (redraw on change)
uint64_t gfx_view_hash(const void *view, size_t n);

#endif
