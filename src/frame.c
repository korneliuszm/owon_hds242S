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

#ifdef BOARD_HDS242S_V12
// The V12 FPGA keeps a frame as at most FRAME_ENTRIES_MAX runs of one pixel value, each at most 255 pixels, in sending
// order; past that the panel repeats the frame's start (hds242s/docs/port-v12-differences.md). Counted as the bands
// go out, so a screen that overflows on hardware shows in frame_entries_max() (read it over SWD).
static uint32_t entries, entries_max;
static unsigned run_len, run_val = 0x100;
static void count_entries(const uint8_t *p, unsigned bytes) {
    for (unsigned i = 0; i < bytes; i++) {
        if (p[i] == run_val * 0x11U && run_len <= 253U) {  // both pixels continue the run: most bytes
            run_len += 2;
            continue;
        }
        unsigned px[2] = {p[i] >> 4, p[i] & 0x0FU};  // the high nibble is the left pixel, sent first
        for (int k = 0; k < 2; k++) {
            if (px[k] != run_val || run_len == 255U) {
                entries++;
                run_len = 0;
                run_val = px[k];
            }
            run_len++;
        }
    }
}
uint32_t frame_entries(void) { return entries; }
uint32_t frame_entries_max(void) { return entries_max; }
#endif

static void blank(void) { gfx_clear(UI_BG); }

void frame_init(const struct frame_hw *h) {
    hw = h;
    ready = true;
}

bool frame_ready(void) { return ready; }

void frame_send(frame_paint_t paint) {
    last = paint;
    uint32_t t0 = hw && hw->cycles ? hw->cycles() : 0;
#ifdef BOARD_HDS242S_V12
    entries = 0, run_len = 0, run_val = 0x100;
#endif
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
#ifdef BOARD_HDS242S_V12
        count_entries(band, BAND_BYTES);
#endif
    }
    lcd_frame_end();
#ifdef BOARD_HDS242S_V12
    if (entries > entries_max) entries_max = entries;
#endif
    gfx_dirty_clear();
    if (hw && hw->cycles) us = (hw->cycles() - t0) / (hw->cycles_per_us ? hw->cycles_per_us : 1U);
}

void frame_resend(void) { frame_send(last ? last : blank); }
void frame_overlay(frame_paint_t overlay) { over = overlay; }
uint32_t frame_us(void) { return us; }
