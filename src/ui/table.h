// Ruled tables in the menus' fonts and colours, for whole-screen pages (mbdiag_view.c, autouart_screen.c). In a lean frame
// (gfx_lean) values take the 12 px font and the rules between columns are dotted.
#ifndef UI_TABLE_H
#define UI_TABLE_H
#include "menu.h"
#include "widgets.h"

#define UI_HEAD_H 15  // a header row with its line
#define UI_STAT_H 29  // a label over its value

// Text in the box x, y, w, h, 5 px in from its sides: a value, or a label in the 12 px font
void ui_cell(int x, int y, int w, int h, const char *s, uint8_t c, int align);
void ui_small(int x, int y, int w, int h, const char *s, uint8_t c, int align);
void ui_rule(int x, int y, int h, uint8_t c);  // between columns
void ui_head(int x, int y, int w, const char *s, int align);
void ui_stat(int i, int n, int y, const char *name, const char *value, uint8_t c);  // cell I of N across the screen
// Two tables of names and values side by side: COL 0 or 1, ROW counted from the headers at Y
void ui_pair_heads(int y, int rows, const char *left, const char *right);
void ui_pair(int col, int y, int row, const char *name, const char *value, uint8_t c);
#endif
