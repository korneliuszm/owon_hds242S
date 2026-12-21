#include "mbdiag.h"
#include "keys.h"
#include "log.h"
#include "ui/menu.h"
#include "ui/widgets.h"
#include <string.h>

#define HOME_ROWS 6
#define LIST_ROWS 9

enum page { HOME, DEVICE, TIMING, MAP, REG, ERRORS, FRAMES, EVENT, OPTIONS, CONFIRM, COUNTS, COVERAGE };
static enum page page, parent, history;
static unsigned row, selected, reg_index, option;
static bool frozen;
static struct mb_event detail, snapshot[MB_ERRORS];
static unsigned saved;
bool mb_visible;

static unsigned visible_id(void) {
    return parent == DEVICE && selected < mb.devices ? mb.dev[selected].id : mb_opt.id;
}
static bool event_ok(const struct mb_event *e) {
    return (!visible_id() || visible_id() == e->data[0]) && (!mb_opt.fc || mb_opt.fc == (e->data[1] & 127));
}
static const struct mb_event *event(unsigned i) {
    if (frozen) return snapshot + i;
    if (page == FRAMES) return mb.recent + (mb.recent_head + MB_FRAMES - 1 - i) % MB_FRAMES;
    return mb.err + (mb.head + MB_ERRORS - 1 - i) % MB_ERRORS;
}
static unsigned count(void) {
    if (page == HOME) return mb.devices;
    if (page == MAP) return mb.regs;
    if (page == OPTIONS) return 11;
    return frozen ? saved : page == FRAMES ? mb.recent_count : mb.errors;
}
static bool include(unsigned i) {
    if (page == HOME) {
        if (mb_opt.id && mb.dev[i].id != mb_opt.id) return false;
        if (!mb_opt.fc) return true;
        for (unsigned j = 0; j < 10; j++)
            if (mb_codes[j] == mb_opt.fc) return mb.dev[i].fc[j] != 0;
        return mb.dev[i].fc[10] != 0;
    }
    if (page == MAP) {
        const struct mb_reg *r = mb.reg + i;
        return (!visible_id() || visible_id() == r->id) && r->input == mb_opt.input &&
               (!mb_opt.changed || !r->baseline || r->base != r->value);
    }
    return page == OPTIONS || event_ok(event(i));
}
static unsigned nth(unsigned n) {
    for (unsigned i = 0; i < count(); i++)
        if (include(i) && !n--) return i;
    return count();
}
static void go(enum page next) {
    page = next;
    row = 0;
}
void mb_open(void) {
    if (mb.state == MB_OFF && !mb_start()) return;
    mb_visible = true;
    mb_home();
}
void mb_home(void) {
    frozen = false;
    go(HOME);
}
static void adjust(int dir) {
    unsigned *opts[] = {&mb_opt.id, &mb_opt.fc, &mb_opt.input, &mb_opt.format, &mb_opt.reference, &mb_opt.changed};
    unsigned max[] = {248, 128, 2, 3, 2, 2};
    if (row < 6) {
        unsigned *v = opts[row];
        *v = (*v + max[row] + dir) % max[row];
    }
}
void mb_key(int key) {
    // F4 is Back wherever it has no work of its own, as in the menus
    if (key == KEY_F4 && (page == TIMING || page == COUNTS || page == REG || page == EVENT || page == OPTIONS ||
                          page == COVERAGE || page == CONFIRM))
        key = KEY_BACK;
    if (page == CONFIRM && key != KEY_F1 && key != KEY_BACK) return;
    if (key == KEY_PLAY) {
        if (mb_active())
            mb_set(MB_HOLD);
        else if (mb.state == MB_HOLD)
            mb_set(MB_WAIT);
        return;
    }
    if (key == KEY_BACK) {
        if (page == HOME)
            mb_visible = false;
        else if (page == EVENT)
            go(history);
        else if (page == REG)
            go(MAP);
        else if (page == TIMING || page == COUNTS)
            go(DEVICE);
        else if (page == MAP || page == ERRORS || page == FRAMES)
            go(parent);
        else
            go(HOME);
        return;
    }
    if (page == CONFIRM) {
        if (key == KEY_F1) {
            if (option == 7)
                mb_start();
            else
                mb.errors = mb.head = 0;
            frozen = false;
            go(HOME);
        }
        return;
    }
    if (page == OPTIONS) {
        if (key == KEY_LEFT || key == KEY_RIGHT) adjust(key == KEY_LEFT ? -1 : 1);
        if (key == KEY_F1) {
            if (row < 6)
                adjust(1);
            else if (row == 6) {
                mb_baseline();
                go(HOME);
            } else if (row == 7) {
                option = row;
                go(CONFIRM);
            } else if (row == 8) {
                mb_set(MB_STOPPED);
                go(HOME);
            } else if (row == 9)
                go(COVERAGE);
            else
                mb_visible = false;
            return;
        }
    }
    if (page == HOME || page == MAP || page == ERRORS || page == FRAMES || page == OPTIONS) {
        if (nth(row) == count()) row = 0;
        unsigned step = (key == KEY_LEFT || key == KEY_RIGHT) ? (page == HOME ? HOME_ROWS : LIST_ROWS) : 1;
        if (key == KEY_UP || (page != OPTIONS && key == KEY_LEFT)) row = row < step ? 0 : row - step;
        if (key == KEY_DOWN || (page != OPTIONS && key == KEY_RIGHT)) {
            while (step-- && nth(row + 1) < count())
                row++;
        }
    }
    if (page == HOME || page == DEVICE) {
        parent = page;
        frozen = false;
        if (key == KEY_F1 && page == HOME && nth(row) < mb.devices) {
            selected = nth(row);
            go(DEVICE);
        } else if (key == KEY_F1 && page == DEVICE)
            go(FRAMES);
        else if (key == KEY_F2)
            go(ERRORS);
        else if (key == KEY_F3)
            go(MAP);
        else if (key == KEY_F4)
            go(page == HOME ? OPTIONS : TIMING);
        else if (key == KEY_RIGHT && page == DEVICE)
            go(COUNTS);
    } else if (page == MAP) {
        if (key == KEY_F1 && nth(row) < mb.regs) {
            reg_index = nth(row);
            go(REG);
        }
        if (key == KEY_F2) mb_opt.format = (mb_opt.format + 1) % 3;
        if (key == KEY_F3) {
            if (!mb.baseline) mb_baseline();
            mb_opt.changed ^= 1;
            row = 0;
        }
        if (key == KEY_F4) {
            mb_opt.input ^= 1;
            row = 0;
        }
    } else if (page == ERRORS || page == FRAMES) {
        if (key == KEY_F1 && nth(row) < count()) {
            history = page;
            detail = *event(nth(row));
            go(EVENT);
        }
        if (key == KEY_F2) {
            frozen = false;
            go(OPTIONS);
        }
        if (key == KEY_F3) {
            if (!frozen) {
                saved = count();
                for (unsigned i = 0; i < saved; i++)
                    snapshot[i] = *event(i);
            }
            frozen = !frozen;
            row = 0;
        }
        if (key == KEY_F4 && page == ERRORS) {
            option = 10;
            go(CONFIRM);
        }
    }
}
static const char *reason(unsigned f) {
    if (f & MB_OVERFLOW) return "Overflow";
    if (f & MB_CUT) return "Cut";
    if (f & MB_SHORT) return "Short";
    if (f & MB_CRC) return "CRC";
    if (f & MB_PAR) return "Parity";
    if (f & MB_FRAME) return "Framing";
    if (f & MB_GAP) return "Frame gap";
    if (f & MB_LENGTH) return "Length/ID";
    if (f & MB_EXCEPTION) return "Exception";
    return f & MB_UNKNOWN ? "Unknown" : "OK";
}
static const char *source_name(char c) {
    return c == 'R' ? "Read" : c == 'W' ? "Write" : c == 'A' ? "Ack" : "?";
}
// --- drawing ------------------------------------------------------------------------------------------------
// The look of the menus and the decode table: a status row, tables with a header, rules between rows and columns, the
// soft-key cards. Painted once per LCD band: rows outside the band are skipped, and nothing here changes the session.
// Text costs the V12 FPGA's frame store most (frame.c): a page too full for it is painted again lean, with the 12 px
// font, dotted rules between columns and only the main columns; test_mbdiag checks that every page then fits.
#define TOP UI_STATUS_H
#define HEAD_H 15
#define PITCH UI_MENU_ROW
#define CELL_H 29
#define TABLE_W 314  // the list tables leave the scroll bar's columns at the right
static char text[48];
#define F(...) (text[log_format(text, sizeof text - 1, __VA_ARGS__)] = 0, text)

static const char *fixed(unsigned v, int decimals) {
    return ui_fmt_fixed(text, (int32_t)v, (uint8_t)decimals);
}
static const char *ms(unsigned us) {  // a response time
    return fixed(us / 10 + (us % 10 >= 5), 2);
}
static const char *secs(uint64_t msecs) {
    fixed((unsigned)(msecs / 100), 1);
    strcat(text, " s");
    return text;
}
static void cell(int x, int y, int w, int h, const char *s, uint8_t c, int align) {
    gfx_text_box(x + 5, y, w - 10, h, s, gfx_lean ? &font_small : &font_medium, c, align);
}
static void rule(int x, int y, int h, uint8_t c) {
    if (!gfx_lean) gfx_vline(x, y, h, c);
    else for (int i = 1; i < h; i += 3) gfx_pixel(x, y + i, UI_MUTED);  // dotted: a third of the entries, brighter to be seen
}
static void small(int x, int y, int w, int h, const char *s, uint8_t c, int align) {
    gfx_text_box(x + 5, y, w - 10, h, s, &font_small, c, align);
}
static void head(int x, int y, int w, const char *s, int align) {
    gfx_fill(x, y, w, HEAD_H - 1, UI_PANEL);
    gfx_hline(x, y + HEAD_H - 1, w, UI_FRAME);
    small(x, y, w, HEAD_H - 1, s, UI_MUTED, align);
}
// A label over its value, N of them across the screen
static void stat(int i, int n, int y, const char *name, const char *value, uint8_t c) {
    int w = GFX_W / n, x = i * w;
    small(x, y + 1, w, 12, name, UI_MUTED, GFX_LEFT);
    cell(x, y + 12, w, 16, value, c, GFX_LEFT);
    if (i) rule(x, y, CELL_H, UI_FRAME);
    if (!i) gfx_hline(0, y + CELL_H - 1, GFX_W, UI_FRAME);
}
// Two tables of names and values side by side: COL 0 or 1, ROW from the headers at Y
static void pair_heads(int y, int rows, const char *left, const char *right) {
    head(0, y, 160, left, GFX_LEFT);
    head(160, y, 160, right, GFX_LEFT);
    for (int i = 1; i <= rows; i++) gfx_hline(0, y + HEAD_H + i * PITCH - 1, GFX_W, UI_FRAME);
    rule(160, y, HEAD_H + rows * PITCH, UI_FRAME);
}
static void pair(int col, int y, int row, const char *name, const char *value, uint8_t c) {
    int ry = y + HEAD_H + row * PITCH;
    if (!gfx_rows_visible(ry, PITCH)) return;
    small(col * 160, ry, 160, PITCH - 1, name, UI_MUTED, GFX_LEFT);
    cell(col * 160, ry, 160, PITCH - 1, value, c, GFX_RIGHT);
}
#define PAIR(col, row, name, ...) pair(col, y, row, name, F(__VA_ARGS__), UI_TEXT)
static uint8_t bad(unsigned n) {
    return n ? UI_RED : UI_TEXT;
}

struct col {
    const char *name;
    uint8_t w, align;
};
static int list_pitch(void) {
    return page == HOME ? 18 : 19;
}
static void columns(const struct col *c, unsigned n, int y, int rows) {
    int x = 0, pitch = list_pitch(), h = HEAD_H + rows * pitch;
    for (unsigned i = 0; i < n; i++) {
        head(x, y, c[i].w, c[i].name, c[i].align);
        x += c[i].w;
    }
    for (int i = 1; i <= rows; i++) gfx_hline(0, y + HEAD_H + i * pitch - 1, x, UI_FRAME);
    x = 0;
    for (unsigned i = 0; i + 1 < n; i++) {
        x += c[i].w;
        rule(x, y, h, UI_FRAME);
    }
}
static unsigned list_rows(void) {
    return page == HOME ? HOME_ROWS : LIST_ROWS;
}
static unsigned matches(void) {
    unsigned n = 0;
    for (unsigned i = 0; i < count(); i++) n += include(i);
    return n;
}
static const char *value_text(char *b, unsigned v) {
    const char *f = mb_opt.format == 0 ? "%u" : mb_opt.format == 1 ? "%d" : "%04X";
    b[log_format(b, 11, f, mb_opt.format == 1 ? (int16_t)v : (int)v)] = 0;
    return b;
}
static void list_row(const struct col *c, unsigned i, int y, bool sel) {
    int x = 0;
#define COL(s, colour) (cell(x, y, c->w, list_pitch() - 1, s, sel && (colour) == UI_RED ? UI_TEXT : (colour), c->align), x += c->w, c++)
    if (page == HOME) {
        const struct mb_device *d = mb.dev + i;
        COL(F("%u", d->id), UI_ACCENT);
        COL(F("%u", d->frames), UI_TEXT);
        COL(F("%u", d->crc), bad(d->crc));
        COL(F("%u", d->exceptions), d->exceptions ? UI_ACCENT : UI_TEXT);
        COL(d->pairs ? ms((unsigned)(d->sum / d->pairs)) : "-", UI_TEXT);
    } else if (page == MAP) {
        const struct mb_reg *r = mb.reg + i;
        char b[12];
        bool ref = mb_opt.reference && r->offset < 9999, moved = r->baseline && r->base != r->value;
        COL(F("%u", r->id), UI_ACCENT);
        COL(F(mb_opt.reference && !ref ? "@%u" : "%u", r->offset + (ref ? r->input ? 30001 : 40001 : 0)), UI_TEXT);
        COL(r->reads ? value_text(b, r->value) : "-", moved ? UI_GREEN : UI_TEXT);
        if (!gfx_lean) COL(r->changes ? value_text(b, r->prev) : "-", UI_MUTED);
        COL(F("%u", r->changes), UI_TEXT);
        if (!gfx_lean) COL(mb.baseline && !r->baseline ? "New" : source_name(r->source), UI_MUTED);
    } else {
        const struct mb_event *e = event(i);
        uint8_t ec = e->flags & ~(MB_EXCEPTION | MB_UNKNOWN) ? UI_RED : e->flags ? UI_ACCENT : UI_GREEN;
        char b[13];
        unsigned n = 0;
        for (unsigned k = 2; k < (gfx_lean ? 4 : 6) && k < e->len; k++) n += log_format(b + n, 4, "%02X ", e->data[k]);
        b[n] = 0;
        COL(fixed(e->ms, 3), UI_TEXT);
        COL(F(ec == UI_RED ? "%u?" : "%u", e->data[0]), UI_ACCENT);
        COL(e->len > 1 ? F("%u", e->data[1] & 127) : "-", UI_TEXT);
        COL(reason(e->flags), ec);
        COL(b, UI_TEXT);
    }
#undef COL
}
static void draw_list(const struct col *c, unsigned ncols, int y) {
    unsigned rows = list_rows(), n = row / rows * rows, total = matches();
    columns(c, ncols, y, (int)rows);
    for (unsigned j = 0; j < rows && n < total; j++, n++) {
        int ry = y + HEAD_H + (int)j * list_pitch();
        if (!gfx_rows_visible(ry, list_pitch())) continue;
        if (row == n) {
            gfx_fill(0, ry, TABLE_W, list_pitch() - 1, UI_SELECT);
            gfx_fill(0, ry, 2, list_pitch() - 1, UI_ACCENT);
        }
        list_row(c, nth(n), ry, row == n);
    }
    if (total > rows) {
        int h = (int)rows * list_pitch(), sy = y + HEAD_H;
        gfx_fill(GFX_W - 4, sy, 2, h, UI_PANEL);
        gfx_fill(GFX_W - 4, sy + h * (int)(row / rows * rows) / (int)total, 2, h * (int)rows / (int)total + 1, UI_MUTED);
    }
}
static void notice(int y, const char *s) {
    int h = HEAD_H + (int)list_rows() * list_pitch(), w = gfx_text_width(s, &font_medium) + 20;
    gfx_fill((TABLE_W - w) / 2, y + h / 2 - 12, w, 24, UI_BG);
    gfx_text_box(0, y + h / 2 - 12, TABLE_W, 24, s, &font_medium, UI_MUTED, GFX_CENTRE);
}
static void status_row(void) {
    static const char *const titles[] = {"Modbus RTU", "Device",  "Timing", "Registers", "Register",  "Errors",
                                         "Frames",     "Event",   "Options", "Confirm",  "Functions", "Capture quality"};
    if (!gfx_rows_visible(0, TOP)) return;
    gfx_hline(0, TOP - 1, GFX_W, UI_FRAME);
    bool stop = mb.state == MB_STOPPED || mb.state == MB_CONFIG || mb.state == MB_OFF, go_on = mb.state == MB_RUN;
    int x = ui_tag(2, 1, 17, mb_states[mb.state], &font_small, stop ? UI_RED : go_on ? UI_GREEN : UI_ACCENT,
                   stop ? UI_WHITE : UI_BLACK) + 6, y = gfx_text_top(1, 17, &font_medium);
    unsigned id = page == DEVICE || page == TIMING || page == COUNTS ? mb.dev[selected].id
                  : page == REG                                      ? mb.reg[reg_index].id
                  : page == MAP || page == ERRORS || page == FRAMES  ? visible_id()
                                                                     : 0;
    if (id) {
        x = gfx_text(x, y, F("Device %u", id), &font_medium, page == DEVICE ? UI_ACCENT : UI_MUTED);
        if (page != DEVICE) x = gfx_text(x + 3, y, UI_TRI_RIGHT, &font_medium, UI_FRAME) + 3;
    }
    if (page != DEVICE) gfx_text(x, y, titles[page], &font_medium, UI_ACCENT);
    unsigned t = (unsigned)(mb.active / 1000000);
    const char *s = t < 3600 ? F("%u:%02u", t / 60, t % 60) : F("%u:%02u:%02u", t / 3600, t / 60 % 60, t % 60);
    int r = GFX_W - 4 - gfx_text_width(s, &font_small);
    gfx_text_box(r, 1, GFX_W - 4 - r, 17, s, &font_small, UI_TEXT, GFX_RIGHT);
    uint8_t c = UI_MUTED;
    s = "";
    if (mb.devfull || mb.mapfull) {
        s = mb.devfull ? "DEV FULL" : "MAP FULL";
        c = UI_RED;
    } else if (page == HOME && !gfx_lean) {
        struct uart_fmt f;
        decode_uart_format(&f);
        s = F("%s %u %u%c%u", decode_rx() ? decode_source() == 1 ? "CH1" : "CH2" : "DIFF",
              mb.baud ? mb.baud : (unsigned)decode_baud(), f.bits, "NOE"[f.parity], f.stop);
    } else if (page == MAP || page == ERRORS || page == FRAMES) {
        unsigned n = matches();
        s = F("%u/%u", n ? row + 1 : 0, n);
    }
    gfx_text_box(r - 112, 1, 104, 17, s, &font_small, c, GFX_RIGHT);
}
static void soft_keys(void) {
    static const char *const formats[] = {"UINT16", "INT16", "HEX"};
    const ui_key_t back = {"Menu", "Back", 0, true}, errors = {"List", "Errors", 0, true}, map = {"List", "Registers", 0, true};
    ui_key_t k[4] = {{0}, {0}, {0}, back};
    bool any = nth(row) < count();
    if (page == HOME || page == DEVICE) {
        k[0] = page == HOME ? (ui_key_t){"Device", "Details", UI_ACCENT, any} : (ui_key_t){"List", "Frames", UI_ACCENT, true};
        k[1] = errors;
        k[2] = map;
        k[3] = page == HOME ? (ui_key_t){"Menu", "Options", 0, true} : (ui_key_t){"Response", "Timing", 0, true};
    } else if (page == MAP) {
        k[0] = (ui_key_t){"Register", "Details", UI_ACCENT, any};
        k[1] = (ui_key_t){"Format", formats[mb_opt.format], 0, true};
        k[2] = (ui_key_t){"Show", mb_opt.changed ? "Changed" : "All", 0, true};
        k[3] = (ui_key_t){"Type", mb_opt.input ? "Input" : "Holding", 0, true};
    } else if (page == ERRORS || page == FRAMES) {
        k[0] = (ui_key_t){"Frame", "Details", UI_ACCENT, any};
        k[1] = (ui_key_t){"Menu", "Filter", 0, true};
        k[2] = (ui_key_t){"List", frozen ? "Frozen" : "Live", frozen ? UI_ACCENT : UI_GREEN, true};
        k[3] = page == ERRORS ? (ui_key_t){"List", "Clear", 0, true} : (ui_key_t){0};
    } else if (page == OPTIONS) {
        k[0] = (ui_key_t){"Option", row < 6 ? "Next" : "Run", UI_ACCENT, true};
    } else if (page == CONFIRM) {
        k[0] = (ui_key_t){"Confirm", "Yes", UI_ACCENT, true};
        k[3] = (ui_key_t){"Confirm", "Cancel", 0, true};
    }
    if (gfx_rows_visible(UI_KEYS_Y, UI_KEYS_H)) ui_softkeys(k, UI_KEYS_Y, UI_KEYS_H, -1);
}
static void draw_home(void) {
    static const struct col cols[] = {{"ID", 44, GFX_RIGHT}, {"Frames", 72, GFX_RIGHT}, {"CRC errors", 72, GFX_RIGHT},
                                      {"Exceptions", 70, GFX_RIGHT}, {"Avg ms", 56, GFX_RIGHT}};
    int c = mb_coverage(), y = TOP;
    if (gfx_rows_visible(y, 2 * CELL_H)) {
        stat(0, 4, y, "Frames", F("%u", mb.frames), UI_TEXT);
        stat(1, 4, y, "Valid", F("%u", mb.valid), UI_GREEN);
        stat(2, 4, y, "CRC errors", F("%u", mb.crc), bad(mb.crc));
        stat(3, 4, y, "Captured", c < 0 ? "-" : F("%d.%d %%", c / 10, c % 10), UI_TEXT);
        y += CELL_H;
        stat(0, 4, y, "Exceptions", F("%u", mb.exceptions), mb.exceptions ? UI_ACCENT : UI_TEXT);
        stat(1, 4, y, "Matched", F("%u", mb.pairs), UI_TEXT);
        stat(2, 4, y, "UART errors", F("%u", mb.uart), bad(mb.uart));
        stat(3, 4, y, "Cut frames", F("%u", mb.cut), UI_TEXT);
    }
    y = TOP + 2 * CELL_H;
    draw_list(cols, 5, y);
    if (!mb.devices)
        notice(y, mb.state == MB_WAIT     ? "Waiting for acquisition: run the scope"
                  : mb.state == MB_CONFIG ? "Setup changed: reset in Options"
                                          : "Waiting for a valid Modbus RTU frame");
    else if (nth(0) == count())
        notice(y, "No address matches the filters");
}
static void draw_device(const struct mb_device *d) {
    static const uint8_t shown[] = {2, 3, 5, 7, 9};
    int y = TOP;
    unsigned ratio = d->checked ? (unsigned)(10000ULL * d->crc / d->checked) : 0;
    pair_heads(y, 7, "Traffic", "Request and response");
    PAIR(0, 0, "Frames", "%u", d->frames);
    PAIR(0, 1, "Valid", "%u", d->valid);
    pair(0, y, 2, "CRC errors", F("%u", d->crc), bad(d->crc));
    pair(0, y, 3, "CRC error rate", F("%u.%02u %%", ratio / 100, ratio % 100), bad(d->crc));
    pair(0, y, 4, "Exceptions", F("%u", d->exceptions), d->exceptions ? UI_ACCENT : UI_TEXT);
    pair(0, y, 5, "First seen", secs(d->first), UI_TEXT);
    pair(0, y, 6, "Last seen", secs(d->seen), UI_TEXT);
    PAIR(1, 0, "Requests", "%u", d->requests);
    PAIR(1, 1, "Responses", "%u", d->replies);
    PAIR(1, 2, "Uncertain", "%u", d->uncertain);
    PAIR(1, 3, "Matched", "%u", d->pairs);
    pair(1, y, 4, "Min, ms", d->pairs ? ms(d->min) : "-", UI_TEXT);
    pair(1, y, 5, "Average, ms", d->pairs ? ms((unsigned)(d->sum / d->pairs)) : "-", UI_TEXT);
    pair(1, y, 6, "Max, ms", d->pairs ? ms(d->max) : "-", UI_TEXT);
    y += HEAD_H + 7 * PITCH;
    if (!gfx_rows_visible(y, UI_KEYS_Y - y)) return;
    for (int i = 0; i < 5; i++) {
        char name[6];
        name[log_format(name, 5, "FC%02u", mb_codes[shown[i]])] = 0;
        stat(i, 5, y, name, F("%u", d->fc[shown[i]]), UI_TEXT);
    }
    if (!gfx_lean) small(0, y + CELL_H, GFX_W, UI_KEYS_Y - y - CELL_H, UI_TRI_RIGHT " All functions", UI_MUTED, GFX_LEFT);
}
static void draw_counts(const struct mb_device *d) {
    static const char *const names[] = {"Read coils",      "Read discrete", "Read holding",    "Read input",
                                        "Write coil",      "Write register", "Write coils",    "Write registers",
                                        "Server ID",       "Read/write", "Other"};
    static const char *const codes[] = {"01", "02", "03", "04", "05", "06", "08", "0A", "0B", "-"};
    static const char *const errors[] = {"Function",  "Address",     "Value",        "Failure",       "Accepted",
                                         "Busy",      "Memory",      "Gateway",     "No reply", "Other"};
    const int pitch = 15;
    head(0, TOP, 30, "FC", GFX_RIGHT);
    head(30, TOP, 90, "Function", GFX_LEFT);
    head(120, TOP, 50, "Count", GFX_RIGHT);
    head(170, TOP, 30, "EX", GFX_RIGHT);
    head(200, TOP, 72, "Exception", GFX_LEFT);
    head(272, TOP, 48, "Count", GFX_RIGHT);
    for (int i = 0; i < 11; i++) {
        int y = TOP + HEAD_H + i * pitch;
        gfx_hline(0, y + pitch - 1, GFX_W, UI_FRAME);
        if (!gfx_rows_visible(y, pitch)) continue;
        small(0, y, 30, pitch - 1, i < 10 ? F("%02u", mb_codes[i]) : "-", UI_MUTED, GFX_RIGHT);
        small(30, y, 90, pitch - 1, names[i], d->fc[i] ? UI_TEXT : UI_MUTED, GFX_LEFT);
        small(120, y, 50, pitch - 1, d->fc[i] ? F("%u", d->fc[i]) : "-", d->fc[i] ? UI_TEXT : UI_MUTED, GFX_RIGHT);
        if (i == 10) continue;
        small(170, y, 30, pitch - 1, codes[i], UI_MUTED, GFX_RIGHT);
        if (!gfx_lean) small(200, y, 72, pitch - 1, errors[i], d->ex[i] ? UI_ACCENT : UI_MUTED, GFX_LEFT);
        small(272, y, 48, pitch - 1, d->ex[i] ? F("%u", d->ex[i]) : "-", d->ex[i] ? UI_ACCENT : UI_MUTED, GFX_RIGHT);
    }
    rule(170, TOP, HEAD_H + 11 * pitch, UI_FRAME);
}
static void draw_timing(const struct mb_device *d) {
    static const char *const bin[] = {"< 5", "5 - 10", "10 - 20", "20 - 50", "50 - 100", "> 100"};
    const int pitch = 20;
    int y = TOP;
    stat(0, 5, y, "Min, ms", d->pairs ? ms(d->min) : "-", UI_TEXT);
    stat(1, 5, y, "Avg, ms", d->pairs ? ms((unsigned)(d->sum / d->pairs)) : "-", UI_GREEN);
    stat(2, 5, y, "Max, ms", d->pairs ? ms(d->max) : "-", UI_TEXT);
    stat(3, 5, y, "Last, ms", d->pairs ? ms(d->last) : "-", UI_TEXT);
    stat(4, 5, y, "Matched", F("%u", d->pairs), UI_TEXT);
    y += CELL_H;
    head(0, y, 76, "Range, ms", GFX_RIGHT);
    head(76, y, 64, "Count", GFX_RIGHT);
    head(140, y, 180, "Share", GFX_LEFT);
    for (int i = 0; i < 6; i++) {
        int ry = y + HEAD_H + i * pitch;
        gfx_hline(0, ry + pitch - 1, GFX_W, UI_FRAME);
        if (!gfx_rows_visible(ry, pitch)) continue;
        unsigned share = d->pairs ? (unsigned)(100ULL * d->hist[i] / d->pairs) : 0;
        cell(0, ry, 76, pitch - 1, bin[i], UI_TEXT, GFX_RIGHT);
        cell(76, ry, 64, pitch - 1, F("%u", d->hist[i]), UI_TEXT, GFX_RIGHT);
        gfx_fill(146, ry + 5, (int)share * 126 / 100 + (d->hist[i] != 0), 9, UI_CH2);
        cell(270, ry, 50, pitch - 1, F("%u %%", share), UI_MUTED, GFX_RIGHT);
    }
    rule(76, y, HEAD_H + 6 * pitch, UI_FRAME);
    rule(140, y, HEAD_H + 6 * pitch, UI_FRAME);
    small(0, y + HEAD_H + 6 * pitch, GFX_W, UI_KEYS_Y - y - HEAD_H - 6 * pitch,
          F("Unmatched frames: %u", d->valid - 2 * d->pairs), UI_MUTED, GFX_LEFT);
}
static void draw_register(const struct mb_reg *r) {
    int y = TOP;
    stat(0, 4, y, r->input ? "Input" : "Holding", F("%u", r->offset), UI_ACCENT);
    stat(1, 4, y, "UINT16", r->reads ? F("%u", r->value) : "-", UI_TEXT);
    stat(2, 4, y, "INT16", r->reads ? F("%d", (int16_t)r->value) : "-", UI_TEXT);
    stat(3, 4, y, "HEX", r->reads ? F("%04X", r->value) : "-", UI_TEXT);
    y += CELL_H;
    if (gfx_rows_visible(y, CELL_H)) {
        for (int i = 0; i < 16; i++) {
            int bit = (r->value >> (15 - i)) & 1;
            gfx_text_box(i * 20, y, 20, 13, F("%d", 15 - i), &font_small, UI_MUTED, GFX_CENTRE);
            gfx_text_box(i * 20, y + 12, 20, 16, r->reads ? bit ? "1" : "0" : "-", &font_medium, bit && r->reads ? UI_GREEN : UI_TEXT, GFX_CENTRE);
            if (i && i % 4 == 0) rule(i * 20, y, CELL_H, UI_FRAME);
        }
    }
    y += CELL_H;
    pair_heads(y, 6, "Values", "Activity");
    bool seen = r->reads != 0;
    pair(0, y, 0, "Previous", r->changes ? F("%u", r->prev) : "-", UI_TEXT);
    pair(0, y, 1, "Lowest", seen ? F("%u", r->min) : "-", UI_TEXT);
    pair(0, y, 2, "Highest", seen ? F("%u", r->max) : "-", UI_TEXT);
    pair(0, y, 3, "Baseline", r->baseline ? F("%u", r->base) : "-", UI_TEXT);
    pair(0, y, 4, "Change from it", r->baseline && seen ? F("%d", (int)r->value - r->base) : "-",
         r->baseline && r->value != r->base ? UI_GREEN : UI_TEXT);
    pair(0, y, 5, "Reference", r->offset < 9999 ? F("%u", r->offset + (r->input ? 30001 : 40001)) : "-", UI_TEXT);
    PAIR(1, 0, "Reads", "%u", r->reads);
    PAIR(1, 1, "Changes", "%u", r->changes);
    pair(1, y, 2, "Last read", seen ? secs(r->time / 1000) : "-", UI_TEXT);
    pair(1, y, 3, "Last change", r->changes ? secs(r->changed) : "-", UI_TEXT);
    pair(1, y, 4, "Written", r->write_source ? F("%u", r->write) : "-", UI_TEXT);
    pair(1, y, 5, "Write status", r->write_source ? source_name(r->write_source) : "-", UI_TEXT);
}
static void draw_event(const struct mb_event *e) {
    int y = TOP;
    bool fault = e->flags & ~(MB_EXCEPTION | MB_UNKNOWN), crc = !(e->flags & (MB_SHORT | MB_CUT | MB_OVERFLOW));
    pair_heads(y, 5, "Frame", "Check and request");
    pair(0, y, 0, "Time, s", fixed(e->ms, 3), UI_TEXT);
    pair(0, y, 1, "Event", reason(e->flags), fault ? UI_RED : e->flags ? UI_ACCENT : UI_GREEN);
    pair(0, y, 2, fault ? "Device (uncertain)" : "Device", F("%u", e->data[0]), UI_TEXT);
    pair(0, y, 3, "Function", e->len > 1 ? F("%u", e->data[1] & 127) : "-", UI_TEXT);
    PAIR(0, 4, "Length, bytes", "%u", e->len);
    pair(1, y, 0, "CRC received", crc ? F("%04X", e->got) : "-", e->flags & MB_CRC ? UI_RED : UI_TEXT);
    pair(1, y, 1, "CRC calculated", crc ? F("%04X", e->calc) : "-", UI_TEXT);
    pair(1, y, 2, "Offset", e->qty ? F("%u", e->offset) : "-", UI_TEXT);
    pair(1, y, 3, "Quantity", e->qty ? F("%u", e->qty) : "-", UI_TEXT);
    PAIR(1, 4, "Flags", "%03X", e->flags);
    y += HEAD_H + 5 * PITCH + 8;
    for (int i = 0; i < 8; i++) {
        head(i * 40, y, 40, i == 0 ? "ID" : i == 1 ? "FC" : F("%d", i + 1), GFX_CENTRE);
        gfx_text_box(i * 40, y + HEAD_H, 40, 19, i < e->len ? F("%02X", e->data[i]) : "", &font_medium, UI_CH2, GFX_CENTRE);
        if (i) rule(i * 40, y, HEAD_H + 20, UI_FRAME);
    }
    gfx_hline(0, y + HEAD_H + 19, GFX_W, UI_FRAME);
    if (e->flags & MB_EXCEPTION)
        cell(0, y + HEAD_H + 22, GFX_W, 20, F("Exception %02X: %s", e->data[2], mb_exception(e->data[2])), UI_ACCENT, GFX_LEFT);
}
static void draw_options(void) {
    static const char *const names[] = {"Device filter", "Function filter", "Register type", "Value format", "Address shown as",
                                        "Changed only",  "Set baseline",    "Reset and start session", "Stop session",
                                        "Capture quality", "Return to scope"};
    static const char *const formats[] = {"UINT16", "INT16", "HEX"};
    for (unsigned i = 0; i < 11; i++) {
        int y = TOP + 3 + (int)i * PITCH + (i > 5 ? 5 : 0);
        if (!gfx_rows_visible(y, PITCH)) continue;
        bool sel = i == row;
        if (sel) {
            gfx_fill(0, y, GFX_W, PITCH, UI_SELECT);
            gfx_fill(0, y, 2, PITCH, UI_ACCENT);
        }
        cell(0, y, 200, PITCH, names[i], UI_TEXT, GFX_LEFT);
        const char *v = i == 0   ? mb_opt.id ? F("%u", mb_opt.id) : "All"
                        : i == 1 ? mb_opt.fc ? F("%u", mb_opt.fc) : "All"
                        : i == 2 ? mb_opt.input ? "Input" : "Holding"
                        : i == 3 ? formats[mb_opt.format]
                        : i == 4 ? mb_opt.reference ? "Reference" : "Offset"
                        : i == 5 ? mb_opt.changed ? "ON" : "OFF"
                                 : "";
        if (i > 5) continue;
        int ty = gfx_text_top(y, PITCH, &font_medium), r = GFX_W - 6;  // the menus' rows: < value > on the selected one
        if (sel) {
            r -= gfx_char_width('>', &font_medium);
            gfx_text(r, ty, ">", &font_medium, UI_MUTED);
            r -= 3;
        }
        r -= gfx_text_width(v, &font_medium);
        gfx_text(r, ty, v, &font_medium, sel ? UI_ACCENT : i == 5 ? mb_opt.changed ? UI_GREEN : UI_MUTED : UI_TEXT);
        if (sel) gfx_text(r - 3 - gfx_char_width('<', &font_medium), ty, "<", &font_medium, UI_MUTED);
    }
    gfx_hline(0, TOP + 3 + 6 * PITCH + 2, GFX_W, UI_FRAME);
}
static void draw_coverage(void) {
    int y = TOP, c = mb_coverage();
    pair_heads(y, 9, "Capture", "Frames");
    pair(0, y, 0, "Captured", c < 0 ? "-" : F("%d.%d %%", c / 10, c % 10), UI_GREEN);
    pair(0, y, 1, "Session", secs(mb.active / 1000), UI_TEXT);
    pair(0, y, 2, "Observed", secs(mb.observed / 1000), UI_TEXT);
    pair(0, y, 3, "Not observed", secs((mb.active - mb.observed) / 1000), UI_TEXT);
    PAIR(0, 4, "Records", "%u", mb.captures);
    PAIR(0, 5, "Gaps", "%u", mb.gaps);
    pair(0, y, 6, "Longest gap", secs(mb.longest / 1000), UI_TEXT);
    pair(0, y, 7, "Devices skipped", F("%u", mb.devfull), bad(mb.devfull));
    pair(0, y, 8, "Registers skipped", F("%u", mb.mapfull), bad(mb.mapfull));
    PAIR(1, 0, "CRC checks", "%u", mb.checked);
    pair(1, y, 1, "CRC errors", F("%u", mb.crc), bad(mb.crc));
    pair(1, y, 2, "UART errors", F("%u", mb.uart), bad(mb.uart));
    pair(1, y, 3, "Length errors", F("%u", mb.length), bad(mb.length));
    PAIR(1, 4, "Short frames", "%u", mb.short_frame);
    PAIR(1, 5, "Cut frames", "%u", mb.cut);
    PAIR(1, 6, "Gaps in frames", "%u", mb.gap);
    PAIR(1, 7, "Overflows", "%u", mb.overflow);
    PAIR(1, 8, "Bytes discarded", "%u", mb.lost);
}
void mb_draw(void) {
    static const struct col regs[] = {{"ID", 38, GFX_RIGHT}, {"Address", 60, GFX_RIGHT}, {"Value", 58, GFX_RIGHT},
                                      {"Previous", 58, GFX_RIGHT}, {"Changes", 56, GFX_RIGHT}, {"Source", 44, GFX_LEFT}};
    static const struct col lean_regs[] = {{"ID", 50, GFX_RIGHT}, {"Address", 88, GFX_RIGHT}, {"Value", 88, GFX_RIGHT},
                                           {"Changes", 88, GFX_RIGHT}};
    static const struct col frames[] = {{"Time, s", 72, GFX_RIGHT}, {"ID", 40, GFX_RIGHT}, {"FC", 34, GFX_RIGHT},
                                        {"Event", 78, GFX_LEFT}, {"Data", 90, GFX_LEFT}};
    gfx_clear(UI_BG);
    status_row();
    switch (page) {
    case HOME: draw_home(); break;
    case DEVICE: draw_device(mb.dev + selected); break;
    case COUNTS: draw_counts(mb.dev + selected); break;
    case TIMING: draw_timing(mb.dev + selected); break;
    case MAP:
        if (gfx_lean) draw_list(lean_regs, 4, TOP);
        else draw_list(regs, 6, TOP);
        if (nth(0) == count()) notice(TOP, mb_opt.changed ? "No changed registers" : "No registers read yet");
        break;
    case REG: draw_register(mb.reg + reg_index); break;
    case ERRORS:
    case FRAMES:
        draw_list(frames, 5, TOP);
        if (nth(0) == count()) notice(TOP, page == ERRORS ? "No errors" : "No frames yet");
        break;
    case EVENT: draw_event(&detail); break;
    case OPTIONS: draw_options(); break;
    case COVERAGE: draw_coverage(); break;
    case CONFIRM:
        ui_msgbox(option == 7 ? "New session" : "Clear errors",
                  option == 7 ? "Reset all counters and start again?" : "Clear the error history?", UI_ACCENT);
        break;
    }
    soft_keys();
}
