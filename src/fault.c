// The main image's fault screen (review P10): startup.c's handler passes the stacked frame; the PC, LR and the fault
// registers go on screen in a frame of their own, and the watchdog resets about 19 s later (dropping the power hold).
#include "fault.h"

#include "frame.h"
#include "gd32f303.h"
#include "lcd.h"
#include "ui/fonts.h"
#include "ui/gfx.h"

static uint32_t regs[5];  // PC, LR, CFSR, HFSR, BFAR

void fault_hex(char *out, uint32_t v) {
    for (int i = 0; i < 8; i++) out[i] = "0123456789ABCDEF"[v >> (28 - 4 * i) & 15U];
    out[8] = 0;
}

static int line(int y, const char *name, uint32_t v) {
    char hex[9];
    fault_hex(hex, v);
    int x = gfx_text(40, y, name, &font_medium, UI_WHITE);
    gfx_text(x, y, hex, &font_medium, UI_WHITE);
    return y + 16;
}

static void paint(void) {
    gfx_clear(UI_BG);
    gfx_fill(30, 50, 260, 140, UI_RED);
    gfx_text(40, 58, "FAULT", &font_medium, UI_WHITE);
    static const char *const names[5] = {"PC   ", "LR   ", "CFSR ", "HFSR ", "BFAR "};
    int y = 78;
    for (int i = 0; i < 5; i++) y = line(y, names[i], regs[i]);
    gfx_text(40, y + 4, "Powers off in about 19 s", &font_small, UI_WHITE);
}

void fault_report(const uint32_t *frame) {
    if (!frame_ready()) return;
    regs[0] = frame[6], regs[1] = frame[5], regs[2] = SCB->CFSR, regs[3] = SCB->HFSR, regs[4] = SCB->BFAR;
    lcd_frame_end();  // a fault inside a frame ends it (that the next then starts at the top row is not checked)
    frame_init(NULL);  // no service between bands from a fault handler
    frame_overlay(NULL);
    frame_send(paint);
    lcd_backlight(300);  // a fault before the first frame finds the panel dark (lcd_init)
}

void fault_trigger(void) {
    __asm volatile("udf #0");  // an undefined instruction: a UsageFault escalated to HardFault
}
