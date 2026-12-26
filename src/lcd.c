#include "lcd.h"

#include "board.h"
#include "boardmap.h"
#include "cal.h"
#include "fpga.h"
#include "log.h"

// Two pixels per byte, even column in the high nibble (bringup-notes section 6). Only the loader uses it: the main
// image draws in bands (frame.c), and --gc-sections drops this buffer there.
static uint8_t frame[LCD_W * LCD_H / 2];

// Stock palette, regs 0xC0-0xCD (RGB565); values 14 and 15 are never written by stock
static const uint16_t palette[14] = {
    0x3A0C, 0x10A3, 0xFF20, 0x6E3E, 0x07E0, 0xCE9B, 0xF8E0,
    0x4A69, 0x2187, 0x7431, 0xFBE4, 0x17DE, 0xB9F7, 0x9CD3,
};

// Panel driver setup: the 48 register writes stock's app sends at every boot (080410A0), {register, value}.
// The bootloader doesn't send them, so without this the panel keeps its power-on defaults.
static const uint8_t panel_setup[][2] = {
    {0x10, 0x09}, {0x11, 0x40}, {0x12, 0x40}, {0x13, 0x7F}, {0x14, 0x41}, {0x15, 0x40}, {0x16, 0x40}, {0x17, 0x2B},
    {0x18, 0x0C}, {0x19, 0xE0}, {0x1B, 0x0C}, {0x1C, 0x38}, {0x1C, 0x38}, {0x40, 0x41}, {0x41, 0x00}, {0x44, 0x40},
    {0x45, 0x00}, {0x46, 0x00}, {0x47, 0x00}, {0x49, 0x04}, {0x4A, 0x00}, {0x20, 0x00}, {0x21, 0x00}, {0x22, 0x00},
    {0x23, 0x00}, {0x24, 0x00}, {0x25, 0x00}, {0x26, 0x00}, {0x27, 0x00}, {0x28, 0x00}, {0x29, 0x00}, {0x30, 0x00},
    {0x31, 0x00}, {0x32, 0x00}, {0x33, 0x00}, {0x34, 0x00}, {0x35, 0x00}, {0x36, 0x00}, {0x37, 0x00}, {0x38, 0x00},
    {0x39, 0x00}, {0x01, 0x00}, {0x02, 0x00}, {0x03, 0x00}, {0x04, 0x78}, {0x05, 0x64}, {0x60, 0x44}, {0x65, 0x00},
};

// The unit record names the panel: +0x7C = 1 this list, else +0x7D = 1 the same with three other values
// (08040FE4). Any other panel has another driver chip (0803B494): not sent, never seen by us.
static void panel_init(void) {
    int type = CAL_REC[0x7C] == 1 ? 0 : CAL_REC[0x7D] == 1 ? 1 : -1;
    if (type < 0) {
        log_printf("lcd: panel type not known (record 7C %02X, 7D %02X), setup not sent", CAL_REC[0x7C],
                   CAL_REC[0x7D]);
        return;
    }
    // Our gateware (ID registers "FH", "DS") has the panel's setup port at FPGA_PANEL on every board
    uint8_t port = boardmap()->panel_port;
    if (port != FPGA_PANEL && fpga_read(0x00) == 0x4648U && fpga_read(0x04) == 0x4453U) port = FPGA_PANEL;
    for (unsigned i = 0; i < sizeof panel_setup / sizeof panel_setup[0]; i++) {
        uint8_t reg = panel_setup[i][0], value = panel_setup[i][1];
        if (type == 1 && reg >= 0x11 && reg <= 0x16) {
            value = reg == 0x11 ? 0x60 : reg == 0x15 ? 0x20 : reg == 0x16 ? 0x30 : value;
        }
        fpga_write(port, (uint16_t)(reg << 8 | value));
        for (uint32_t t0 = board_millis(); board_millis() - t0 <= 5U;) {  // stock waits 5 ms after each
            board_watchdog_feed();
        }
    }
    log_printf("lcd: panel setup sent (type %d)", type);
}

// The main image starts dark: the panel still shows the loader's picture until its first frame (powermgr_frame_shown)
#ifdef FLASH_FOR_APP
#define BOOT_DUTY 0
#else
#define BOOT_DUTY 300
#endif

void lcd_init(void) {
    lcd_backlight(BOOT_DUTY);
    fpga_write(FPGA_RUN, 1);
    lcd_palette(palette, 14);
    panel_init();
}

void lcd_palette(const uint16_t *rgb565, int n) {
    for (int i = 0; i < n && i < 14; i++) {
        fpga_write((uint8_t)(FPGA_PALETTE + i), rgb565[i]);
    }
}

void lcd_backlight(uint16_t duty) { fpga_write(FPGA_BACKLIGHT, duty > 1000 ? 1000 : duty); }

uint8_t *lcd_frame(void) { return frame; }

void lcd_frame_begin(void) { fpga_write(FPGA_LCD_WRITE, 1); }
void lcd_frame_end(void) { fpga_write(FPGA_LCD_WRITE, 0); }

// By the CPU, bound by the EXMC write cycle (about 0.17 us a half-word)
void lcd_frame_rows(const uint8_t *rows, unsigned bytes) {
    const uint16_t *half = (const uint16_t *)(const void *)rows;
    volatile uint16_t *data = fpga_reg(FPGA_LCD_DATA);
    for (unsigned i = 0; i < bytes / 2; i++) {
        *data = half[i];
    }
}

void lcd_flush(void) {
    lcd_frame_begin();
    lcd_frame_rows(frame, sizeof frame);
    lcd_frame_end();
}
