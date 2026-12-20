// The main image's screen in bands (docs/internals.md "Frame path"). A paint function draws the whole screen with gfx;
// frame_send() runs it once per band of FRAME_BAND_ROWS rows into one small buffer and sends each band to the FPGA as
// soon as it is drawn, so no whole picture is kept in RAM. Hardware-free but for lcd.h (host-tested).
#ifndef FRAME_H
#define FRAME_H

#include <stdbool.h>
#include <stdint.h>

#define FRAME_BAND_ROWS 48  // 7,680 bytes; five bands a frame

typedef void (*frame_paint_t)(void);

struct frame_hw {
    void (*service)(void);     // between bands, inside the frame: must not draw or touch the FPGA (USART0's ring)
    uint32_t (*cycles)(void);  // a free-running counter for frame_us(), or NULL
    uint32_t cycles_per_us;
};

void frame_init(const struct frame_hw *hw);  // NULL: no service, no timing (the fault screen, host tests)
bool frame_ready(void);                      // frame_init() ran: the FPGA is up
// Blocks until the whole frame is out (a band takes the paint's time plus about 1.3 ms). The paint must draw every
// pixel (start with gfx_clear) and give the same picture each time it runs within a frame.
void frame_send(frame_paint_t paint);
void frame_resend(void);                   // the last paint again (a background of UI_BG before any)
void frame_overlay(frame_paint_t overlay);  // drawn over the paint in every band until NULL (the power-off box)
uint32_t frame_us(void);                   // the last frame, painting and sending, in microseconds
#ifdef BOARD_HDS242S_V12
#define FRAME_ENTRIES_MAX 8192U  // the V12 FPGA's frame store, in runs (frame.c)
uint32_t frame_entries(void);              // the last frame's runs as the V12 FPGA stores them
uint32_t frame_entries_max(void);          // the most sent since boot: over FRAME_ENTRIES_MAX, a screen overflowed
uint32_t frame_lean_frames(void);          // frames sent lean (gfx_lean) as the full one would have overflowed
#endif

#endif
