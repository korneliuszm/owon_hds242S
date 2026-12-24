// Menus from static tables. Values live in the application: the menu reads and writes them through ops by id.
// Keys: Up/Down select, Right/F1 enter or step forward, Left/F2 step back (or leave), Back/F4 leave.
#ifndef UI_MENU_H_INCLUDED
#define UI_MENU_H_INCLUDED

#include <stdbool.h>
#include <stdint.h>

#include "widgets.h"

#define UI_CHOICE_CUSTOM (-1)  // current setting is outside the list, forward selects its first entry
enum { UI_ITEM_MENU, UI_ITEM_CHOICE, UI_ITEM_TOGGLE, UI_ITEM_NUMBER, UI_ITEM_ACTION };

typedef struct {
    int32_t min, max;  // in units of 10^-decimals
    uint8_t decimals, digits;
    const char *unit;
                       // (decimals UI_NUM_HEX: hex digits, all of them shown)
    bool grid;         // the editor starts on the 1-2-...-9 x 10^n grid (ui_numedit_grid); the set function may clamp
} ui_num_t;

typedef struct ui_page ui_page_t;

typedef struct {
    const char *name;
    uint8_t kind;      // UI_ITEM_*
    uint16_t id;       // passed to ops; the application's own numbering
    const void *ref;   // MENU: ui_page_t; CHOICE: NULL-terminated const char *[]; NUMBER: ui_num_t
} ui_item_t;

#define UI_NO_JUMP 0xFFU

struct ui_page {
    const char *title;
    const ui_item_t *items;
    uint8_t count;
    // Optional: the row F1-F3 jump to and open (F4 stays Back); UI_NO_JUMP leaves the key as it is. Their cards
    // show those rows. A short way into a long list.
    const uint8_t *jump;
    // Optional {action row, row}: on that row F2 and F3 step it back and forward, and F1 runs the action while the
    // action row is enabled (else F1 is blank). Puts Decode's Auto UART under F1 of the Protocol row.
    const uint8_t *lead;
};

typedef struct {
    int32_t (*get)(uint16_t id);           // CHOICE: index, TOGGLE: 0/1, NUMBER: fixed-point value
    void (*set)(uint16_t id, int32_t v);
    void (*action)(uint16_t id);           // ACTION rows; may be NULL
    bool (*enabled)(uint16_t id);          // may be NULL (all enabled); disabled rows are muted, not changed
    int32_t (*quantum)(uint16_t id);       // NUMBER: the smallest change that applies, or 0; may be NULL
    // CHOICE: a value no name of the list gives; NUMBER: its value in other words, which the hex editor shows beside its
    // digits; else NULL. May be NULL
    const char *(*text)(uint16_t id);
} ui_menu_ops_t;

#define UI_MENU_DEPTH 4

typedef struct {
    const ui_page_t *page;
    uint8_t sel, top;  // selected row, first row shown
} ui_menu_level_t;

typedef struct {
    const ui_menu_ops_t *ops;
    uint8_t depth;  // 0: closed
    ui_menu_level_t stack[UI_MENU_DEPTH];
    bool editing;
    ui_numedit_t edit;
} ui_menu_t;

// ui_menu_key results
enum { UI_MENU_IGNORED, UI_MENU_REDRAW, UI_MENU_CHANGED, UI_MENU_CLOSED };

void ui_menu_open(ui_menu_t *m, const ui_page_t *root, const ui_menu_ops_t *ops);
bool ui_menu_is_open(const ui_menu_t *m);
int ui_menu_key(ui_menu_t *m, int key);
const ui_item_t *ui_menu_item(const ui_menu_t *m);  // selected row, NULL when closed
uint32_t ui_menu_state(const ui_menu_t *m);  // depth | editing << 7 | selected row id << 16; 0 when closed
// Panel between the status bar and the card keys, and the keys for the current row
void ui_menu_draw(const ui_menu_t *m);
void ui_menu_keys(const ui_menu_t *m, ui_key_t keys[4]);
// The value text of an item (choice name, ON/OFF, formatted number); BUF holds at least 24 bytes
const char *ui_menu_value(const ui_menu_t *m, const ui_item_t *it, char *buf);

#define UI_MENU_X 4
#define UI_MENU_Y (UI_STATUS_H + 2)
#define UI_MENU_W (GFX_W - 8)
#define UI_MENU_H (UI_KEYS_Y - 2 - UI_MENU_Y)
#define UI_MENU_ROW 16

#endif
