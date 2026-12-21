// Tables of the Modbus diagnostics and Auto UART pages (table.h)
#include "table.h"

void ui_cell(int x, int y, int w, int h, const char *s, uint8_t c, int align) {
    gfx_text_box(x + 5, y, w - 10, h, s, gfx_lean ? &font_small : &font_medium, c, align);
}
void ui_rule(int x, int y, int h, uint8_t c) {
    if (!gfx_lean) gfx_vline(x, y, h, c);
    else for (int i = 1; i < h; i += 3) gfx_pixel(x, y + i, UI_MUTED);  // dotted: a third of the entries, brighter to be seen
}
void ui_small(int x, int y, int w, int h, const char *s, uint8_t c, int align) {
    gfx_text_box(x + 5, y, w - 10, h, s, &font_small, c, align);
}
void ui_head(int x, int y, int w, const char *s, int align) {
    gfx_fill(x, y, w, UI_HEAD_H - 1, UI_PANEL);
    gfx_hline(x, y + UI_HEAD_H - 1, w, UI_FRAME);
    ui_small(x, y, w, UI_HEAD_H - 1, s, UI_MUTED, align);
}
// A label over its value, N of them across the screen
void ui_stat(int i, int n, int y, const char *name, const char *value, uint8_t c) {
    int w = GFX_W / n, x = i * w;
    ui_small(x, y + 1, w, 12, name, UI_MUTED, GFX_LEFT);
    ui_cell(x, y + 12, w, 16, value, c, GFX_LEFT);
    if (i) ui_rule(x, y, UI_STAT_H, UI_FRAME);
    if (!i) gfx_hline(0, y + UI_STAT_H - 1, GFX_W, UI_FRAME);
}
// Two tables of names and values side by side: COL 0 or 1, ROW from the headers at Y
void ui_pair_heads(int y, int rows, const char *left, const char *right) {
    ui_head(0, y, 160, left, GFX_LEFT);
    ui_head(160, y, 160, right, GFX_LEFT);
    for (int i = 1; i <= rows; i++) gfx_hline(0, y + UI_HEAD_H + i * UI_MENU_ROW - 1, GFX_W, UI_FRAME);
    ui_rule(160, y, UI_HEAD_H + rows * UI_MENU_ROW, UI_FRAME);
}
void ui_pair(int col, int y, int row, const char *name, const char *value, uint8_t c) {
    int ry = y + UI_HEAD_H + row * UI_MENU_ROW;
    if (!gfx_rows_visible(ry, UI_MENU_ROW)) return;
    ui_small(col * 160, ry, 160, UI_MENU_ROW - 1, name, UI_MUTED, GFX_LEFT);
    ui_cell(col * 160, ry, 160, UI_MENU_ROW - 1, value, c, GFX_RIGHT);
}
