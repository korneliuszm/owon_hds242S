// 320x240 display, 4 bits per pixel, fed through the FPGA. Pixel value 0 shows the FPGA layer, 1 white, 2 black,
// 3-15 palette registers 0xC0-0xCC (measured, docs/re/bringup-notes.md section 6).
#ifndef LCD_DISPLAY_H
#define LCD_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

#define LCD_W 320
#define LCD_H 240

void lcd_init(void);  // backlight (off in the main image), layers, the panel driver's setup (about 0.3 s), stock's palette
void lcd_palette(const uint16_t *rgb565, int n);  // regs 0xC0.. from RGB565[0..n-1]
void lcd_backlight(uint16_t duty);                // reg 0xAD, clamped to 1000
// A frame to the FPGA: LCD_WRITE = 1, the 19,200 half-words of the 4-bpp picture from the top row down (two pixels a
// byte), LCD_WRITE = 0. All by the CPU; the main image sends it band by band (frame.c), with pauses between bands.
void lcd_frame_begin(void);
void lcd_frame_rows(const uint8_t *rows, unsigned bytes);  // the next rows: 160 bytes a row, about 27 us
void lcd_frame_end(void);
// The loader: one whole frame in RAM (38,400 bytes, for gfx_init()), sent at once (blocks about 3.2 ms)
uint8_t *lcd_frame(void);
void lcd_flush(void);

#endif
