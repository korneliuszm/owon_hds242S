#include "frame.h"

#include "lcd.h"
#include "ui/gfx.h"

#define BAND_BYTES (FRAME_BAND_ROWS * GFX_W / 2)
_Static_assert(GFX_H % FRAME_BAND_ROWS == 0, "bands of equal height");

static uint8_t band[BAND_BYTES] __attribute__((aligned(4)));  // the glyph path writes words, the send reads half-words
static const struct frame_hw *hw;
static bool ready;
static frame_paint_t last, over;
static uint32_t us;

static void blank(void) { gfx_clear(UI_BG); }

void frame_init(const struct frame_hw *h) {
    hw = h;
    ready = true;
}

bool frame_ready(void) { return ready; }

#if defined(BOARD_HDS242S_V12) && defined(__arm__)
// HDS242S V12: the board's gateware shows the last rows of a frame streamed in bands with pauses between them as a
// copy of the top rows (2026-12-19, the owner's unit), while stock streams the whole frame in one go. The V12 MCU
// has 96 KB of RAM, so bands 1-4 are painted into the 32 KB above the 64 KB the image links into, band 0 into the
// band buffer, and the frame then goes out as one stream, as stock sends it.
#define HIRAM_FRAME ((uint8_t *)0x20010000U)
_Static_assert((GFX_H / FRAME_BAND_ROWS - 1) * BAND_BYTES <= 0x8000U, "bands 1-4 fit the RAM above 64 KB");
#define FRAME_WHOLE 1
#endif

void frame_send(frame_paint_t paint) {
    last = paint;
    uint32_t t0 = hw && hw->cycles ? hw->cycles() : 0;
#ifdef FRAME_WHOLE
    for (int y0 = 0; y0 < GFX_H; y0 += FRAME_BAND_ROWS) {
        if (y0 && hw && hw->service) hw->service();
        uint8_t *dst = y0 ? HIRAM_FRAME + (y0 / FRAME_BAND_ROWS - 1) * BAND_BYTES : band;
        gfx_band(dst, y0, FRAME_BAND_ROWS);
        paint();
        if (over) {
            gfx_clip_reset();
            over();
        }
    }
    lcd_frame_begin();
    lcd_frame_rows(band, BAND_BYTES);
    lcd_frame_rows(HIRAM_FRAME, (GFX_H / FRAME_BAND_ROWS - 1) * BAND_BYTES);
    lcd_frame_end();
    gfx_dirty_clear();
#else
    lcd_frame_begin();
    for (int y0 = 0; y0 < GFX_H; y0 += FRAME_BAND_ROWS) {
        if (y0 && hw && hw->service) hw->service();
        gfx_band(band, y0, FRAME_BAND_ROWS);
        paint();
        if (over) {
            gfx_clip_reset();
            over();
        }
        lcd_frame_rows(band, BAND_BYTES);
    }
    lcd_frame_end();
    gfx_dirty_clear();
#endif
    if (hw && hw->cycles) us = (hw->cycles() - t0) / (hw->cycles_per_us ? hw->cycles_per_us : 1U);
}

void frame_resend(void) { frame_send(last ? last : blank); }
void frame_overlay(frame_paint_t overlay) { over = overlay; }
uint32_t frame_us(void) { return us; }
