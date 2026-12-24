#include "menu.h"

#include "../keys.h"

#define ROWS ((UI_MENU_H - 18) / UI_MENU_ROW)

void ui_menu_open(ui_menu_t *m, const ui_page_t *root, const ui_menu_ops_t *ops) {
    m->ops = ops;
    m->depth = 1;
    m->stack[0].page = root;
    m->stack[0].sel = 0;
    m->stack[0].top = 0;
    m->editing = false;
}

bool ui_menu_is_open(const ui_menu_t *m) { return m->depth > 0; }

const ui_item_t *ui_menu_item(const ui_menu_t *m) {
    if (!m->depth) {
        return 0;
    }
    const ui_page_t *p = m->stack[m->depth - 1].page;
    return &p->items[m->stack[m->depth - 1].sel];
}

static int choice_count(const ui_item_t *it) {
    const char *const *c = it->ref;
    int n = 0;
    while (c[n]) {
        n++;
    }
    return n;
}

static bool enabled(const ui_menu_t *m, const ui_item_t *it) {
    // A submenu row has no setting (id 0), so it always opens
    if (it->kind == UI_ITEM_MENU) return true;
    if (m->ops->enabled && !m->ops->enabled(it->id)) return false;
    if (it->kind == UI_ITEM_NUMBER) {  // a value past the editor's range stays read-only: its first key would clamp and apply it
        const ui_num_t *n = it->ref;
        int32_t v = m->ops->get(it->id);
        return v >= n->min && v <= n->max;
    }
    return true;
}

const char *ui_menu_value(const ui_menu_t *m, const ui_item_t *it, char *buf) {
    int32_t v = it->kind == UI_ITEM_MENU || it->kind == UI_ITEM_ACTION ? 0 : m->ops->get(it->id);
    switch (it->kind) {
    case UI_ITEM_CHOICE: {
        const char *t = m->ops->text ? m->ops->text(it->id) : 0;
        if (t) return t;
        int n = choice_count(it);
        if (v == UI_CHOICE_CUSTOM) return "Custom";
        return ((const char *const *)it->ref)[v >= 0 && v < n ? v : 0];
    }
    case UI_ITEM_TOGGLE:
        return v ? "ON" : "OFF";
    case UI_ITEM_NUMBER: {
        const ui_num_t *num = it->ref;
        const char *t = m->ops->text ? m->ops->text(it->id) : 0;
        if (t) return t;
        if (num->decimals == UI_NUM_HEX) {
            buf[0] = '0', buf[1] = 'x', buf[2 + num->digits] = 0;
            for (int i = 0; i < num->digits; i++) buf[1 + num->digits - i] = "0123456789ABCDEF"[v >> 4 * i & 15];
            return buf;
        }
        ui_fmt_fixed(buf, v, num->decimals);
        char *e = buf;
        while (*e) {
            e++;
        }
        for (const char *u = num->unit; u && *u && e < buf + 23; u++) {
            *e++ = *u;
        }
        *e = 0;
        return buf;
    }
    default:
        return "";
    }
}

static void step(ui_menu_t *m, const ui_item_t *it, int dir) {
    int32_t v = m->ops->get(it->id);
    if (it->kind == UI_ITEM_TOGGLE) {
        m->ops->set(it->id, !v);
    } else {
        int n = choice_count(it);
        if (v == UI_CHOICE_CUSTOM && dir < 0) v = 0;
        m->ops->set(it->id, (v + dir + n) % n);
    }
}

static int leave(ui_menu_t *m) {
    m->depth--;
    return m->depth ? UI_MENU_REDRAW : UI_MENU_CLOSED;
}

static int enter(ui_menu_t *m, const ui_item_t *it) {
    switch (it->kind) {
    case UI_ITEM_MENU:
        if (m->depth < UI_MENU_DEPTH) {
            m->stack[m->depth].page = it->ref;
            m->stack[m->depth].sel = 0;
            m->stack[m->depth].top = 0;
            m->depth++;
        }
        return UI_MENU_REDRAW;
    case UI_ITEM_CHOICE:
    case UI_ITEM_TOGGLE:
        step(m, it, 1);
        return UI_MENU_CHANGED;
    case UI_ITEM_NUMBER: {
        const ui_num_t *n = it->ref;
        ui_numedit_begin(&m->edit, m->ops->get(it->id), n->min, n->max, n->decimals, n->digits, n->unit);
        if (n->grid) ui_numedit_grid(&m->edit);
        if (m->ops->quantum) ui_numedit_quantum(&m->edit, m->ops->quantum(it->id));
        if (n->decimals == UI_NUM_HEX && m->ops->text) m->edit.unit = m->ops->text(it->id);
        m->editing = true;
        return UI_MENU_REDRAW;
    }
    default:
        if (m->ops->action) {
            m->ops->action(it->id);
        }
        return UI_MENU_CHANGED;
    }
}

static int edit_key(ui_menu_t *m, const ui_item_t *it, int key) {
    switch (ui_numedit_key(&m->edit, key)) {
    case UI_EDIT_CHANGED:
        if (m->edit.value != m->ops->get(it->id)) {
            m->ops->set(it->id, m->edit.value);  // applied live, so the effect shows while editing
            if (m->edit.decimals == UI_NUM_HEX && m->ops->text) m->edit.unit = m->ops->text(it->id);
            if (((const ui_num_t *)it->ref)->grid || m->edit.quantum) {
                m->edit.value = m->ops->get(it->id);  // the next step starts from what applied
            }
            return UI_MENU_CHANGED;
        }
        return UI_MENU_REDRAW;
    case UI_EDIT_DONE:
        m->editing = false;
        m->ops->set(it->id, m->edit.value);
        return UI_MENU_CHANGED;
    case UI_EDIT_CANCEL:
        m->editing = false;
        m->ops->set(it->id, m->edit.start);
        return UI_MENU_CHANGED;
    default:
        return UI_MENU_IGNORED;
    }
}

static void select(ui_menu_level_t *s, int row) {
    s->sel = (uint8_t)row;
    if (s->sel < s->top) {
        s->top = s->sel;
    } else if (s->sel >= s->top + ROWS) {
        s->top = (uint8_t)(s->sel - ROWS + 1);
    }
}

// The page's lead row is the selected one: F2 and F3 step it back and forward, F1 runs the action while it is enabled
static bool lead_active(const ui_menu_t *m) {
    const ui_menu_level_t *s = &m->stack[m->depth - 1];
    const uint8_t *l = s->page->lead;
    return l && l[0] < s->page->count && s->sel == l[1];
}

int ui_menu_key(ui_menu_t *m, int key) {
    if (!m->depth) {
        return UI_MENU_IGNORED;
    }
    const ui_item_t *it = ui_menu_item(m);
    if (m->editing) {
        return edit_key(m, it, key);
    }
    ui_menu_level_t *s = &m->stack[m->depth - 1];
    int n = s->page->count;
    if (s->page->jump && key >= KEY_F1 && key <= KEY_F3 && s->page->jump[key - KEY_F1] < n) {
        select(s, s->page->jump[key - KEY_F1]);
        it = ui_menu_item(m);
        return enabled(m, it) ? enter(m, it) : UI_MENU_REDRAW;
    }
    if (lead_active(m) && key >= KEY_F1 && key <= KEY_F3) {
        const ui_item_t *act = &s->page->items[s->page->lead[0]];
        if (key != KEY_F1) {
            if (!enabled(m, it)) return UI_MENU_IGNORED;
            step(m, it, key == KEY_F2 ? -1 : 1);
            return UI_MENU_CHANGED;
        }
        if (enabled(m, act)) {
            if (m->ops->action) m->ops->action(act->id);
            return UI_MENU_CHANGED;
        }
        return UI_MENU_IGNORED;  // no Auto UART for this protocol: F1 is blank
    }
    switch (key) {
    case KEY_UP:
    case KEY_DOWN:
        select(s, (s->sel + (key == KEY_UP ? n - 1 : 1)) % n);
        return UI_MENU_REDRAW;
    case KEY_RIGHT:
    case KEY_F1:
        return enabled(m, it) ? enter(m, it) : UI_MENU_IGNORED;
    case KEY_LEFT:
    case KEY_F2:
        if (it->kind == UI_ITEM_CHOICE || it->kind == UI_ITEM_TOGGLE) {
            if (!enabled(m, it)) {
                return UI_MENU_IGNORED;
            }
            step(m, it, -1);
            return UI_MENU_CHANGED;
        }
        return key == KEY_LEFT ? leave(m) : UI_MENU_IGNORED;
    case KEY_BACK:
    case KEY_F4:
        return leave(m);
    default:
        return UI_MENU_IGNORED;
    }
}

static void draw_title(const ui_menu_t *m, int x, int y, int w) {
    int tx = x + 6;
    for (int i = 0; i < m->depth; i++) {
        bool last = i == m->depth - 1;
        int ty = gfx_text_top(y + 1, 16, &font_medium);  // the header: rows 1-16, its line at 17
        tx = gfx_text(tx, ty, m->stack[i].page->title, &font_medium, last ? UI_ACCENT : UI_MUTED);
        if (!last) {
            tx = gfx_text(tx + 3, ty, UI_TRI_RIGHT, &font_medium, UI_FRAME) + 3;
        }
    }
    const ui_menu_level_t *s = &m->stack[m->depth - 1];
    char pos[8], *p = pos;
    int a = s->sel + 1, b = s->page->count;
    if (a >= 10) *p++ = (char)('0' + a / 10);
    *p++ = (char)('0' + a % 10);
    *p++ = '/';
    if (b >= 10) *p++ = (char)('0' + b / 10);
    *p++ = (char)('0' + b % 10);
    *p = 0;
    gfx_text_box(x, y + 1, w - 8, 16, pos, &font_medium, UI_MUTED, GFX_RIGHT);  // the title's font
}

static void draw_row(const ui_menu_t *m, const ui_item_t *it, int x, int y, int w, bool sel) {
    bool on = enabled(m, it);
    if (sel) {
        gfx_fill(x, y, w, UI_MENU_ROW, UI_SELECT);
        gfx_fill(x, y, 2, UI_MENU_ROW, UI_ACCENT);
    }
    uint8_t nc = on ? UI_TEXT : UI_MUTED;
    gfx_text_box(x + 6, y, w - 100, UI_MENU_ROW, it->name, &font_medium, nc, GFX_LEFT);  // name and value in one font
    int vx = x + w - 6;  // right edge of the value column
    char buf[24];
    switch (it->kind) {
    case UI_ITEM_MENU:
        gfx_text(vx - 6, y + 4, UI_TRI_RIGHT, &font_small, sel ? UI_ACCENT : UI_MUTED);
        break;
    case UI_ITEM_TOGGLE: {
        bool v = m->ops->get(it->id) != 0;
        gfx_text_box(vx - 60, y, 60, UI_MENU_ROW, v ? "ON" : "OFF", &font_medium, v ? UI_GREEN : UI_MUTED, GFX_RIGHT);  // the row's font
        break;
    }
    case UI_ITEM_NUMBER:
        if (sel && m->editing) {
            ui_numedit_draw(&m->edit, vx - 120, y, 120, UI_MENU_ROW, &font_medium);
            break;
        }
        // fall through
    case UI_ITEM_CHOICE: {
        const char *v = it->kind == UI_ITEM_NUMBER && !on ? "--" : ui_menu_value(m, it, buf);  // unused: no value
        uint8_t vc = !on ? UI_MUTED : sel ? UI_ACCENT : UI_TEXT;
        int ty = gfx_text_top(y, UI_MENU_ROW, &font_medium);  // values in font_medium, as the names
        if (sel && it->kind == UI_ITEM_CHOICE && on) {
            int r = gfx_text(vx - gfx_char_width('>', &font_medium), ty, ">", &font_medium, UI_MUTED);
            int vw = gfx_text_width(v, &font_medium);
            int l = r - gfx_char_width('>', &font_medium) - 3 - vw;
            gfx_text(l, ty, v, &font_medium, vc);
            gfx_text(l - 3 - gfx_char_width('<', &font_medium), ty, "<", &font_medium, UI_MUTED);
        } else {
            gfx_text_box(vx - 110, y, 110, UI_MENU_ROW, v, &font_medium, vc, GFX_RIGHT);
        }
        break;
    }
    default:
        break;
    }
}

void ui_menu_draw(const ui_menu_t *m) {
    if (!m->depth) {
        return;
    }
    const ui_menu_level_t *s = &m->stack[m->depth - 1];
    int n = s->page->count;
    const int x = UI_MENU_X, y = UI_MENU_Y, w = UI_MENU_W, h = 20 + (n < ROWS ? n : ROWS) * UI_MENU_ROW;
    gfx_fill(x + 3, y + 3, w, h, UI_BLACK);  // shadow over the trace
    ui_panel(x, y, w, h);
    draw_title(m, x, y, w);
    gfx_hline(x + 1, y + 17, w - 2, UI_FRAME);
    for (int i = s->top; i < n && i < s->top + ROWS; i++) {
        draw_row(m, &s->page->items[i], x + 2, y + 18 + (i - s->top) * UI_MENU_ROW, w - 8, i == s->sel);
    }
    if (n > ROWS) {
        int th = ROWS * UI_MENU_ROW, ty = y + 18;
        gfx_fill(x + w - 4, ty, 2, th, UI_BG);
        gfx_fill(x + w - 4, ty + th * s->top / n, 2, th * ROWS / n, UI_MUTED);
    }
    ui_key_t keys[4];
    ui_menu_keys(m, keys);
    ui_softkeys(keys, UI_KEYS_Y, UI_KEYS_H, -1);
}

void ui_menu_keys(const ui_menu_t *m, ui_key_t keys[4]) {
    for (int i = 0; i < 4; i++) {
        keys[i] = (ui_key_t){0};
    }
    const ui_item_t *it = ui_menu_item(m);
    if (!it) {
        return;
    }
    if (m->editing) {
        ui_numedit_keys(&m->edit, keys);
        return;
    }
    bool on = enabled(m, it);
    static const char *const verbs[] = {"Open", "Next", "Switch", "Edit", "Run"};
    const ui_page_t *p = m->stack[m->depth - 1].page;
    if (lead_active(m)) {
        const ui_item_t *act = &p->items[p->lead[0]];
        if (enabled(m, act)) keys[0] = (ui_key_t){act->name, "Run", UI_ACCENT, true};
        keys[1] = (ui_key_t){it->name, "Previous", 0, on};
        keys[2] = (ui_key_t){it->name, "Next", 0, on};
    } else if (p->jump) {  // F1-F3 name the rows they jump to
        for (int i = 0; i < 3; i++) {
            const ui_item_t *j = p->jump[i] < p->count ? &p->items[p->jump[i]] : 0;
            if (j) keys[i] = (ui_key_t){j->name, verbs[j->kind], 0, enabled(m, j)};
        }
    } else {
        keys[0] = (ui_key_t){it->name, verbs[it->kind], UI_ACCENT, on};
        if (it->kind == UI_ITEM_CHOICE) {
            keys[1] = (ui_key_t){it->name, "Previous", 0, on};
        }
    }
    keys[3] = (ui_key_t){"Menu", m->depth > 1 ? "Back" : "Close", 0, true};
}

uint32_t ui_menu_state(const ui_menu_t *m) {
    const ui_item_t *it = ui_menu_item(m);
    if (!it) return 0;
    return m->depth | (m->editing ? 0x80U : 0U) | (uint32_t)it->id << 16;
}
