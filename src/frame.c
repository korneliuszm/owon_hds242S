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

void frame_send(frame_paint_t paint) {
    last = paint;
    uint32_t t0 = hw && hw->cycles ? hw->cycles() : 0;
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
    if (hw && hw->cycles) us = (hw->cycles() - t0) / (hw->cycles_per_us ? hw->cycles_per_us : 1U);
}

void frame_resend(void) { frame_send(last ? last : blank); }
void frame_overlay(frame_paint_t overlay) { over = overlay; }
uint32_t frame_us(void) { return us; }
