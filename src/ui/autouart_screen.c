#include "autouart_screen.h"
#include "table.h"
#include <string.h>

#define TOP UI_STATUS_H
#define ROW_H 17
static const char *const labels[] = {"IDLE", "READ", "SCAN", "READY", "ERROR"};

static const char *number(char *b, int n) {
    return ui_fmt_fixed(b, n, 0);
}
static const char *voltage(char *b, const struct au_session *a, int v, bool about) {
    b[0] = '~';
    ui_fmt_si_short(b + about, (v - a->offset) * a->volts, "V");
    return b;
}
static const char *format(char *b, const struct uart_fmt *f) {
    b[0] = (char)('0' + f->bits);
    b[1] = "NOE"[f->parity];
    b[2] = (char)('0' + f->stop);
    b[3] = 0;
    return b;
}
static void status_row(const struct au_view *v, enum au_state st) {
    if (!gfx_rows_visible(0, TOP)) return;
    char b[16];
    gfx_hline(0, TOP - 1, GFX_W, UI_FRAME);
    bool bad = st == AU_ERROR;
    int x = ui_tag(2, 1, 17, labels[st], &font_small, bad ? UI_RED : st == AU_READY ? UI_GREEN : UI_ACCENT, bad ? UI_WHITE : UI_BLACK) + 6;
    int y = gfx_text_top(1, 17, &font_medium);
    x = gfx_text(x, y, "Auto UART", &font_medium, v->details && st == AU_READY ? UI_MUTED : UI_ACCENT);
    if (v->details && st == AU_READY) {
        x = gfx_text(x + 3, y, UI_TRI_RIGHT, &font_medium, UI_FRAME) + 3;
        gfx_text(x, y, "Details", &font_medium, UI_ACCENT);
    }
    strcpy(b, "CH");
    number(b + 2, (int)v->source);
    int r = GFX_W - 8 - gfx_text_width(b, &font_small);
    ui_tag(r, 1, 17, b, &font_small, ui_channel_colour((int)v->source), UI_BLACK);
    if (v->busy) ui_tag(r - 9 - gfx_text_width("BUSY", &font_small), 1, 17, "BUSY", &font_small, UI_RED, UI_WHITE);
    else if (st == AU_READY) {
        number(b, (int)v->index + 1);
        strcat(b, "/");
        number(b + strlen(b), (int)v->session->result.count);
        gfx_text_box(r - 44, 1, 38, 17, b, &font_small, UI_MUTED, GFX_RIGHT);
    }
}
// Rows of a name and an explanation, the names' column W wide
static void guide(int y, int w, const char *left, const char *right, const char *const rows[][2], int n) {
    ui_head(0, y, w, left, GFX_LEFT);
    ui_head(w, y, GFX_W - w, right, GFX_LEFT);
    for (int i = 0; i < n; i++) {
        int ry = y + UI_HEAD_H + i * ROW_H;
        ui_cell(0, ry, w, ROW_H - 1, rows[i][0], UI_TEXT, GFX_LEFT);
        ui_small(w, ry, GFX_W - w, ROW_H - 1, rows[i][1], UI_TEXT, GFX_LEFT);
        gfx_hline(0, ry + ROW_H - 1, GFX_W, UI_FRAME);
    }
    ui_rule(w, y, UI_HEAD_H + n * ROW_H, UI_FRAME);
}
static void start_page(const char *error) {
    static const char *const scans[][2] = {{"F1  Quick", "Common rates and formats, one record"},
                                           {"F2  Deep", "More formats, nonstandard rates"}};
    static const char *const tips[][2] = {{"Few frames", "Lengthen the timebase"},
                                          {"Few samples per bit", "Shorten the timebase"},
                                          {"Clipping, low signal", "Change V/div"}};
    int y = TOP;
    if (error) {
        ui_head(0, y, GFX_W, "Last scan", GFX_LEFT);
        ui_cell(0, y + UI_HEAD_H, GFX_W, 22, error, UI_RED, GFX_LEFT);
        gfx_hline(0, y + UI_HEAD_H + 22, GFX_W, UI_FRAME);
        y += UI_HEAD_H + 23;
    }
    guide(y, 90, "Scan", "What it tries", scans, 2);
    guide(y + UI_HEAD_H + 2 * ROW_H + 8, 150, "If the scan fails", "Try", tips, 3);
}
static void candidates(const struct au_view *v, int y) {
    static const struct {
        const char *name;
        uint8_t w, align;
    } cols[] = {{"#", 26, GFX_RIGHT}, {"Baud", 76, GFX_RIGHT}, {"Format", 54, GFX_CENTRE}, {"Polarity", 64, GFX_LEFT},
                {"Valid", 54, GFX_RIGHT}, {"Match", 46, GFX_RIGHT}};
    const struct au_result *r = &v->session->result;
    int x = 0;
    for (int i = 0; i < 6; x += cols[i++].w) ui_head(x, y, cols[i].w, cols[i].name, cols[i].align);
    for (unsigned i = 0; i < AU_KEEP; i++) {
        int ry = y + UI_HEAD_H + (int)i * ROW_H;
        gfx_hline(0, ry + ROW_H - 1, GFX_W, UI_FRAME);
        if (i >= r->count || !gfx_rows_visible(ry, ROW_H)) continue;
        const struct au_match *m = r->best + i;
        if (i == v->index) {
            gfx_fill(0, ry, GFX_W, ROW_H - 1, UI_SELECT);
            gfx_fill(0, ry, 2, ROW_H - 1, UI_ACCENT);
        }
        char b[6][20];
        number(b[0], (int)i + 1);
        number(b[1], (int)m->baud);
        format(b[2], &m->fmt);
        strcpy(b[3], m->inv ? "Inverted" : "Normal");
        number(b[4], m->stats.valid);
        strcat(b[4], "/");
        number(b[4] + strlen(b[4]), m->stats.full);
        number(b[5], m->score);
        x = 0;
        for (int k = 0; k < 6; x += cols[k++].w)
            ui_cell(x, ry, cols[k].w, ROW_H - 1, b[k], k == 1 ? UI_ACCENT : UI_TEXT, cols[k].align);
    }
    x = 0;
    for (int i = 0; i < 5; i++) ui_rule(x += cols[i].w, y, UI_HEAD_H + AU_KEEP * ROW_H, UI_FRAME);
}
// The first bytes, hex over the character
static void preview(const struct uart_trial_stats *s, int y) {
    static const char hex[] = "0123456789ABCDEF";
    ui_head(0, y, GFX_W, "First bytes", GFX_LEFT);
    if (!gfx_rows_visible(y, UI_HEAD_H + 33)) return;
    for (int i = 0; i < 12; i++) {
        int x = 4 + i * 26;
        if (i && i % 4 == 0) ui_rule(x, y + UI_HEAD_H, 32, UI_FRAME);
        if (i >= s->full) continue;
        unsigned c = s->bytes[i];
        char h[3] = {hex[c >> 4], hex[c & 15], 0}, ch[2] = {c >= 32 && c < 127 ? (char)c : '.', 0};
        gfx_text_box(x, y + UI_HEAD_H, 26, 16, h, &font_small, UI_TEXT, GFX_CENTRE);
        gfx_text_box(x, y + UI_HEAD_H + 16, 26, 16, ch, &font_small, UI_CH2, GFX_CENTRE);
    }
    gfx_hline(0, y + UI_HEAD_H + 32, GFX_W, UI_FRAME);
}
static void details(const struct au_session *a, const struct au_match *m) {
    const struct au_result *r = &a->result;
    const struct uart_trial_stats *s = &m->stats;
    char b[24];
    int y = TOP;
    float diff = 10000.f * ((float)m->measured / m->baud - 1);
    ui_stat(0, 4, y, m->custom ? "Custom baud" : "Baud", number(b, (int)m->baud), UI_ACCENT);
    ui_stat(1, 4, y, "Measured", number(b, (int)m->measured), UI_TEXT);
    ui_fmt_fixed(b, (int)(diff + (diff < 0 ? -.5f : .5f)), 2);
    ui_stat(2, 4, y, "Difference", strcat(b, " %"), UI_TEXT);
    format(b, &m->fmt);
    ui_stat(3, 4, y, "Format", strcat(b, m->inv ? " inv." : ""), UI_TEXT);
    y += UI_STAT_H;
    ui_pair_heads(y, 6, "Signal", "Frames");
    ui_pair(0, y, 0, "Low", voltage(b, a, r->level.low, a->uncertain), UI_TEXT);
    ui_pair(0, y, 1, "High", voltage(b, a, r->level.high, a->uncertain), UI_TEXT);
    ui_pair(0, y, 2, "Threshold", voltage(b, a, (r->level.hi + r->level.lo) / 2, false), UI_TEXT);
    ui_pair(0, y, 3, "Idle level", m->inv ? "Low" : "High", UI_TEXT);
    ui_pair(0, y, 4, "Bit time", ui_fmt_si_short(b, 1.f / m->measured, "s"), UI_TEXT);
    ui_pair(0, y, 5, "Samples/bit", ui_fmt_fixed(b, (int)(10 * r->fs / m->measured + .5f), 1), UI_TEXT);
    ui_pair(1, y, 0, "Complete", number(b, s->full), UI_TEXT);
    ui_pair(1, y, 1, "Valid", number(b, s->valid), UI_GREEN);
    ui_pair(1, y, 2, "Stop errors", number(b, s->framing), s->framing ? UI_RED : UI_TEXT);
    ui_pair(1, y, 3, "Parity errors", number(b, s->parity), s->parity ? UI_RED : UI_TEXT);
    ui_pair(1, y, 4, "Cut", number(b, s->cut), UI_TEXT);
    ui_pair(1, y, 5, "Match", number(b, m->score), UI_TEXT);
}
static void soft_keys(const struct au_view *v, enum au_state st) {
    ui_key_t k[4] = {{0}, {0}, {0}, {"Menu", "Back", 0, true}};
    if (st == AU_READY) {
        k[0] = (ui_key_t){"Settings", "Apply", UI_ACCENT, true};
        k[1] = (ui_key_t){"Candidate", "Next", 0, v->session->result.count > 1};
        k[2] = (ui_key_t){"Scan", "Again", 0, true};
        k[3] = (ui_key_t){"Show", v->details ? "List" : "Details", 0, true};
    } else if (st == AU_IDLE || st == AU_ERROR) {
        k[0] = (ui_key_t){"Scan", "Quick", UI_ACCENT, true};
        k[1] = (ui_key_t){"Scan", "Deep", 0, true};
    } else k[3] = (ui_key_t){"Scan", "Cancel", 0, true};
    if (gfx_rows_visible(UI_KEYS_Y, UI_KEYS_H)) ui_softkeys(k, UI_KEYS_Y, UI_KEYS_H, -1);
}
void ui_autouart_draw(const struct au_view *v) {
    const struct au_session *a = v->session;
    enum au_state st = a ? a->state : AU_IDLE;
    if (st == AU_READY && v->index >= a->result.count) st = AU_SCAN;
    gfx_fill(0, 0, GFX_W, GFX_H, UI_BG);
    status_row(v, st);
    soft_keys(v, st);
    if (st == AU_IDLE || st == AU_ERROR) {
        start_page(st == AU_ERROR ? a->result.reason : NULL);
        return;
    }
    if (st != AU_READY) {
        gfx_text_box(0, 90, GFX_W, 20, a->deep ? "Deep scan" : "Quick scan", &font_medium, UI_TEXT, GFX_CENTRE);
        gfx_text_box(0, 110, GFX_W, 20, st == AU_ACQUIRE ? "Reading a record..." : "Comparing rates and formats...", &font_small,
                     UI_MUTED, GFX_CENTRE);
        return;
    }
    const struct au_result *r = &a->result;
    const struct au_match *m = r->best + v->index;
    int y;
    if (v->details) {
        details(a, m);
        y = TOP + UI_STAT_H + UI_HEAD_H + 6 * UI_MENU_ROW + 4;
    } else {
        candidates(v, TOP);
        preview(&m->stats, TOP + UI_HEAD_H + AU_KEEP * ROW_H);
        y = TOP + 2 * UI_HEAD_H + AU_KEEP * ROW_H + 34;
    }
    if (r->multiple) {
        const struct au_match *other = r->best + (v->index ? 0 : 1);
        const char *why = other->baud != m->baud           ? "Close match: competing bit periods"
                          : other->inv != m->inv           ? "Close match: both polarities fit"
                          : other->fmt.stop != m->fmt.stop ? "Close match: idle may be an extra stop bit"
                                                           : "Close match: data may include a parity bit";
        ui_small(0, y, GFX_W, 15, why, UI_ACCENT, GFX_LEFT);
        y += 15;
    }
    if (r->limited && (v->details || !r->multiple)) ui_small(0, y, GFX_W, 15, "Timing from the first 512 gaps only", UI_MUTED, GFX_LEFT);
}
