#include "widgets.h"

#include <string.h>

#include "../hot.h"
#include "../keys.h"

static const int32_t pow10[10] = {1, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 100000000, 1000000000};

uint8_t ui_channel_colour(int ch) { return ch == 2 ? UI_CH2 : UI_CH1; }

int ui_tag(int x, int y, int h, const char *text, const gfx_font_t *f, uint8_t bg, uint8_t fg) {
    int w = gfx_text_width(text, f) + 6;
    gfx_round_fill(x, y, w, h, bg);
    gfx_text_box(x, y, w, h, text, f, fg, GFX_CENTRE);
    return x + w;
}

int ui_hv_mark(int x, int y, int h) {
    int w = h + h / 4, cx = x + w / 2;
    for (int r = 0; r < h; r++) {  // the triangle, apex up
        int hw = r * (w - 1) / 2 / (h - 1);
        gfx_hline(cx - hw, y + r, 2 * hw + 1, UI_CH1);
    }
    static const int8_t bolt[4][2] = {{11, 5}, {8, 10}, {12, 10}, {9, 15}};  // in a 20 x 16 box
    for (int i = 0; i < 3; i++) {
        int x0 = x + bolt[i][0] * w / 20, y0 = y + bolt[i][1] * h / 16;
        int x1 = x + bolt[i + 1][0] * w / 20, y1 = y + bolt[i + 1][1] * h / 16 - (i == 2);
        gfx_line(x0, y0, x1, y1, UI_BLACK);
        gfx_line(x0 + 1, y0, x1 + 1, y1, UI_BLACK);
    }
    return x + w;
}

void ui_panel(int x, int y, int w, int h) {
    gfx_fill(x + 1, y + 1, w - 2, h - 2, UI_PANEL);
    gfx_rect(x, y, w, h, UI_FRAME);
}

// The charging bolt, 5x5, our own drawing (stock draws an 8x14 bitmap); the icon's inside is 11x5
static const uint8_t bolt[5] = {0x06, 0x0C, 0x0E, 0x06, 0x0C};

void ui_battery(int x, int y, int percent, bool low, bool charging) {
    uint8_t frame = low ? UI_RED : UI_TEXT;
    gfx_rect(x, y, 15, 9, frame);
    gfx_fill(x + 15, y + 2, 2, 5, frame);
    if (percent < 0) {
        gfx_text_box(x + 1, y, 13, 9, "?", &font_small, UI_MUTED, GFX_CENTRE);
        return;
    }
    int fill = (percent > 100 ? 100 : percent) * 11 / 100;
    if (low && fill < 2) fill = 2;  // the red stays visible however low the curve puts the percentage
    gfx_fill(x + 2, y + 2, fill, 5, low ? UI_RED : percent < 40 ? UI_CH1 : UI_GREEN);  // yellow below 40 %
    if (charging) {
        for (int r = 0; r < 5; r++) {
            for (int c = 0; c < 5; c++) {
                if (bolt[r] & (0x10 >> c)) gfx_pixel(x + 5 + c, y + 2 + r, UI_WHITE);
            }
        }
    }
}

int ui_battery_text(int x, int percent, uint8_t colour) {
    if (percent < 0) return x - 5;
    char pct[8];
    ui_fmt_fixed(pct, percent > 100 ? 100 : percent, 0);
    size_t n = strlen(pct);
    pct[n] = '%';
    pct[n + 1] = 0;
    int r = x - 3 - gfx_text_width(pct, &font_small);
    gfx_text(r, ui_readout_y(0), pct, &font_small, colour);
    return r - 6;
}

int ui_link_marks(int r, bool usb, bool ble) {
    if (usb) {
        r -= gfx_text_width(UI_USB_MARK, &font_small) + 6;
        ui_tag(r, 1, 17, UI_USB_MARK, &font_small, UI_TEXT, UI_BLACK);
        r -= 3;
    }
    if (ble) {
        r -= gfx_text_width(UI_BLE_MARK, &font_small) + 6;
        ui_tag(r, 1, 17, UI_BLE_MARK, &font_small, UI_CH2, UI_BLACK);
        r -= 3;
    }
    return r;
}

int ui_status_bar(const ui_status_t *s) {
    gfx_fill(0, 0, GFX_W, UI_STATUS_H - 1, UI_BG);
    gfx_hline(0, UI_STATUS_H - 1, GFX_W, UI_FRAME);
    // One pill: the state's word (RUN/STOP without one), green running, orange waiting, red stopped
    const char *word = s->state ? s->state : s->running ? "RUN" : "STOP";
    bool stop = !s->running || word[0] == 'S', wait = !stop && word[0] == 'W';
    ui_tag(2, 1, 17, word, &font_small, stop ? UI_RED : wait ? UI_ACCENT : UI_GREEN, stop ? UI_WHITE : UI_BLACK);
    int r = GFX_W - 2 - 17;
    ui_battery(r, 5, s->battery, s->battery_low, s->battery_charging);
    r = ui_battery_text(r, s->battery, UI_TEXT);
    if (s->gen) {
        r -= gfx_text_width(UI_GEN_MARK, &font_small) + 6;
        ui_tag(r, 1, 17, UI_GEN_MARK, &font_small, UI_GREEN, UI_BLACK);  // output on: green, as ON everywhere
        r -= 3;
    }
    return ui_link_marks(r, s->usb, s->ble);
}

const gfx_font_t *ui_card_value_font(const char *v) {
    return gfx_text_width(v, &font_medium) <= UI_KEY_W - 6 ? &font_medium : &font_small;
}

void ui_softkeys(const ui_key_t keys[4], int y, int h, int selected) {
    gfx_fill(0, y, GFX_W, h, UI_BG);
    bool cards = h >= 26;
    for (int i = 0; i < 4; i++) {
        const ui_key_t *k = &keys[i];
        int x = 2 + i * (UI_KEY_W + UI_KEY_GAP);
        int cy = y + 1, ch = h - 1;
        bool untitled = !k->title || !k->title[0], empty = untitled && !k->value;  // a value alone fills the key
        bool sel = i == selected && k->live && !empty, live = k->live && !empty;
        uint8_t fill = sel ? (k->colour ? k->colour : UI_ACCENT) : live ? UI_PANEL : UI_BG;
        if (cards) {  // rounded at the top; the bottom corners fall off the panel as OpenOSC's
            gfx_fill(x + 1, cy, UI_KEY_W - 2, 1, live ? fill : UI_FRAME);
            gfx_fill(x, cy + 1, UI_KEY_W, ch - 1, live ? fill : UI_FRAME);
            if (!live) gfx_fill(x + 1, cy + 1, UI_KEY_W - 2, ch - 1, UI_BG);
        } else {
            gfx_round_fill(x, cy, UI_KEY_W, ch, sel ? fill : UI_FRAME);
            gfx_fill(x + 1, cy + 1, UI_KEY_W - 2, ch - 2, fill);
        }
        if (empty) {
            continue;
        }
        uint8_t tc = sel ? UI_BLACK : k->live ? UI_MUTED : UI_FRAME;
        uint8_t vc = sel ? UI_BLACK : !k->live ? UI_MUTED : k->colour ? k->colour : UI_TEXT;
        if (cards) {  // OpenOSC's: the title at the top left, the value under it
            // equal margins: the title's capitals from row 4, the value's from row 17 to 27 (14 px; 12 px shares the baseline)
            if (!untitled) gfx_text_box(x + 4, cy + 2, UI_KEY_W - 6, 13, k->title, &font_small, k->value ? tc : vc, GFX_LEFT);
            if (k->value) {
                const gfx_font_t *vf = ui_card_value_font(k->value);
                int vcap = vf->ascent - 1;
                gfx_text_box(x + 4, cy + 28 - vcap - 2, UI_KEY_W - 6, vcap + 4, k->value, vf, vc, GFX_LEFT);
            }
        } else if (untitled) {
            gfx_text_box(x + 3, cy, ui_softkey_value_w(NULL), ch, k->value, ui_card_value_font(k->value), vc, GFX_CENTRE);
        } else {  // one line: the title (the scope's quiet keys: its letter), the value after it, both in one font
            const char *val = k->value ? k->value : "";
            int tw = gfx_text_width(k->title, &font_medium) + 4;
            const gfx_font_t *f = tw + gfx_text_width(val, &font_medium) <= UI_KEY_W - 6 ? &font_medium : &font_small;
            tw = gfx_text_width(k->title, f) + 4;
            gfx_text_box(x + 3, cy, UI_KEY_W - 6, ch, k->title, f, k->value ? tc : vc, GFX_LEFT);
            if (k->value) gfx_text_box(x + 3 + tw, cy, UI_KEY_W - 6 - tw, ch, val, f, vc, GFX_LEFT);
        }
    }
}

int ui_softkey_value_w(const char *title) {
    return title && title[0] ? UI_KEY_W - 9 - gfx_text_width(title, &font_small) : UI_KEY_W - 6;
}

#define READOUT_GAP 2

int ui_readout_y(int y) { return gfx_text_top(y + 1, 17, &font_small); }  // as the pills beside: rows 1-17

int ui_edge_icon(int x, int y, unsigned edge, uint8_t c) {
    bool falling = edge == 1;
    int lo = y + 10, hi = y, step = x + 4, m = y + 5, tip = falling ? 1 : -1;
    gfx_vline(step, hi, 11, c);
    if (edge == 2) {
        gfx_hline(x, hi, 9, c);
        gfx_hline(x, lo, 9, c);
        for (int i = 1; i <= 2; i++) {
            gfx_hline(step - i, hi + 1 + i, 2 * i + 1, c);
            gfx_hline(step - i, lo - 1 - i, 2 * i + 1, c);
        }
        return x + 9;
    }
    gfx_hline(x, falling ? hi : lo, 5, c);  // before the edge
    gfx_hline(step, falling ? lo : hi, 5, c);  // after it
    for (int i = 1; i <= 2; i++) gfx_hline(step - i, m - tip * i, 2 * i + 1, c);  // the arrowhead on the edge
    return x + 9;
}

#ifndef FLASH_FOR_LOADER  // no font_large there
// The meter's digits at one height for every reading: the widest's ("-18.888", a 5-digit reading's leading 1 a narrow half
// digit as on a 19999-count LCD) at width 8/10 of the height zoom; one too wide for that (5 digits led by 0, 2-9) takes 7/10
#define METER_WIDEST "-88.888"
#define HALF_W 9  // the half digit's cell: the '1' glyph's segments are its rightmost columns
int ui_meter_digits(int x, int y, int w, int h, const char *value, uint8_t colour) {
    const gfx_font_t *f = &font_large;
    const char *d = value[0] == '-' ? value + 1 : value;
    int n = 0;
    for (const char *s = d; *s; s++) n += *s >= '0' && *s <= '9';
    int cut = gfx_char_width('1', f) - HALF_W - f->spacing;  // the half digit's blank columns, left out
    bool half = n == 5 && d[0] == '1';
    int yn = h * 1000 / f->height, fit = w * 1000 * 10 / ((gfx_text_width(METER_WIDEST, f) - cut) * 8);  // in 1/1000
    if (fit < yn) yn = fit;
    int vw = gfx_text_width(value, f) - (half ? cut : 0), xn = yn * 8 / 10;
    if (vw * xn / 1000 > w) xn = yn * 7 / 10;
    int dh = f->height * yn / 1000, top = y + (h - dh) / 2, cx = x + w - vw * xn / 1000;
    if (half) {  // the sign, the 1 drawn left by its blank columns, the rest
        cx = gfx_text_zoom_xy(cx, top, d == value ? "" : "-", f, colour, xn, 1000, yn, 1000);
        gfx_text_zoom_xy(cx - cut * xn / 1000, top, "1", f, colour, xn, 1000, yn, 1000);
        cx += (HALF_W + f->spacing) * xn / 1000;
        d++;
    } else {
        d = value;
    }
    gfx_text_zoom_xy(cx, top, d, f, colour, xn, 1000, yn, 1000);
    return dh;
}
#endif

static bool is_finite(float v) { return v == v && v < 3e38f && v > -3e38f; }

// A trend's bars: each covers G readings from their lowest to their highest and reaches the one before. Returns how many
// rows the bars newly cross, two colour runs each; DRAW false only counts. K scales a value to rows above BASE, from LO.
static int trend_bars(const ui_trend_t *t, int g, int ox, int ow, int base, float lo, float k, bool draw) {
    int crossed = 0, was0 = 0, was1 = -1, d = t->slots > 1 ? t->slots - 1 : 1;
    for (int i = -(t->first % g); i < t->n; i += g) {  // a bar keeps its readings as the ring moves on
        int top = 0, bot = -1, from = i > 0 ? i : 0, to = i + g < t->n ? i + g : t->n;
        for (int j = from; j < to; j++) {
            int c = (t->first + j) % t->cap;
            if (!is_finite(t->lo[c]) || !is_finite(t->hi[c])) continue;
            int y0 = base - (int)((t->hi[c] - lo) * k + 0.5f), y1 = base - (int)((t->lo[c] - lo) * k + 0.5f);
            if (bot < top || y0 < top) top = y0;
            if (y1 > bot) bot = y1;
        }
        if (bot >= top) {
            if (was1 >= was0) {
                if (top > was1) top = was1;
                if (bot < was0) bot = was0;
            }
            int a = top > was0 ? top : was0, b = bot < was1 ? bot : was1;  // the rows shared with the bar before
            crossed += bot - top + 1 - (b >= a ? b - a + 1 : 0);
            int x0 = ox + ow - 1 - (t->n - 1 - from) * (ow - 1) / d;
            int x1 = to < t->n ? ox + ow - 2 - (t->n - 1 - to) * (ow - 1) / d : ox + ow - 1;
            if (draw) gfx_fill(x0, top, x1 - x0 + 1, bot - top + 1, t->colour);
        }
        was0 = top, was1 = bot;
    }
    return crossed;
}

void ui_trend(int x, int y, int w, int h, const ui_trend_t *t, int most) {
    if (!gfx_rows_visible(y, h)) return;  // counted several times when noisy: only in its bands
    const int lw = 54, fh = font_small.height;  // scale labels at the right: "-183.3mV" is 54 px in Helvetica 12
    int gw = w - lw - 4, ox = x + 1, ow = gw - 2, oy = y + 2, oh = h - 4;
    gfx_fill(x, y, w, h, UI_BG);
    gfx_rect(x, y, gw, h, UI_FRAME);
    float lo = 0, hi = 0;
    bool have = false;
    for (int i = 0; i < t->n; i++) {
        int k = (t->first + i) % t->cap;
        if (is_finite(t->lo[k]) && is_finite(t->hi[k])) {
            lo = !have || t->lo[k] < lo ? t->lo[k] : lo;
            hi = !have || t->hi[k] > hi ? t->hi[k] : hi;
            have = true;
        }
    }
    if (!have) {
        gfx_text_box(x, y, gw, h, t->n ? "OL" : "no readings yet", &font_small, t->n ? UI_ACCENT : UI_MUTED,
                     GFX_CENTRE);
        return;
    }
    float span = hi - lo, min = t->min_span > 0 ? t->min_span : 1e-9f;
    if (span < min) {
        float mid = (hi + lo) / 2;
        lo = mid - min / 2;
        hi = mid + min / 2;
        span = min;
    }
    lo -= span / 8;  // headroom
    hi += span / 8;
    float k = (oh - 1) / (hi - lo);
    if (lo < 0 && hi > 0) {
        gfx_hdots(ox, oy + oh - 1 - (int)(-lo * k + 0.5f), ow, 3, UI_MUTED);  // zero
    }
    int g = 1, base = oy + oh - 1;
    while (g < 32 && trend_bars(t, g, ox, ow, base, lo, k, false) > most) g *= 2;  // noisy: wider bars
    trend_bars(t, g, ox, ow, base, lo, k, true);
    for (int i = 0; i < t->n; i++) {
        int c = (t->first + i) % t->cap;
        if (!(is_finite(t->lo[c]) && is_finite(t->hi[c])) && t->hi[c] > 0) {  // OL at the top edge
            gfx_vline(ox + ow - 1 - (t->n - 1 - i) * (ow - 1) / (t->slots > 1 ? t->slots - 1 : 1), y + 1, 3, UI_ACCENT);
        }
    }
    char lh[24], ll[24];
    int lx = x + gw + 4;
    ui_fmt_si_short(lh, hi, t->unit), ui_fmt_si_short(ll, lo, t->unit);
    if (!strcmp(lh, ll)) ui_fmt_si(lh, hi, t->unit), ui_fmt_si(ll, lo, t->unit);  // "1.5MHz" twice: all four digits
    gfx_text_box(lx, y, lw, fh, lh, &font_small, UI_MUTED, GFX_LEFT);
    gfx_text_box(lx, y + h - fh, lw, fh, ll, &font_small, UI_MUTED, GFX_LEFT);
    if (t->span) {
        gfx_text_box(lx, y + (h - fh) / 2, lw, fh, t->span, &font_small, UI_FRAME, GFX_LEFT);
    }
}

#ifndef FLASH_FOR_LOADER  // the loaders' box stays as it was (their bytes unchanged)
// A line of the box: tab-separated cells make a table, the first at the left, the others right-aligned in equal columns
static void msg_line(int x, int y, int w, int h, char *line) {
    int cells = 1;
    for (char *c = line; *c; c++) cells += *c == '\t';
    if (cells == 1) {
        gfx_text_box(x, y, w, h, line, &font_medium, UI_TEXT, GFX_LEFT);
        return;
    }
    int first = 54, colw = (w - first) / (cells - 1);
    char *s = line;
    for (int i = 0; i < cells; i++) {
        char *e = s;
        while (*e && *e != '\t') e++;
        char end = *e;
        *e = 0;
        if (i == 0) gfx_text_box(x, y, first, h, s, &font_small, UI_TEXT, GFX_LEFT);
        else gfx_text_box(x + first + (i - 1) * colw, y, colw, h, s, &font_small, UI_TEXT, GFX_RIGHT);
        if (!end) break;
        s = e + 1;
    }
}
#endif

void ui_msgbox(const char *title, const char *text, uint8_t accent) {
    int lines = 1;
    for (const char *p = text; *p; p++) {
        lines += *p == '\n';
    }
#ifndef FLASH_FOR_LOADER
    bool table = false;
    for (const char *p = text; *p; p++) table |= *p == '\t';
    const int w = table ? 300 : 240, lh = table ? font_small.height : font_medium.height;  // a table: wider, at 12 px (its runs at 14: 8,992)
#else
    const int w = 240, lh = 14;
#endif
    int h = 18 + lines * lh + 8;
    int x = (GFX_W - w) / 2, y = (GFX_H - h) / 2;
    gfx_fill(x + 3, y + 3, w, h, UI_BLACK);  // shadow
    gfx_fill(x, y, w, h, UI_PANEL);
    gfx_rect(x, y, w, h, accent);
    gfx_fill(x + 1, y + 1, w - 2, 16, accent);
    gfx_text_box(x + 6, y + 1, w - 12, 16, title, &font_medium, UI_BLACK, GFX_LEFT);
    char line[48];
    int ly = y + 22;
    const char *p = text;
    while (*p || p == text) {
        int n = 0;
        while (*p && *p != '\n' && n < (int)sizeof line - 1) {
            line[n++] = *p++;
        }
        line[n] = 0;
#ifndef FLASH_FOR_LOADER
        msg_line(x + 8, ly, w - 16, lh, line);
#else
        gfx_text_box(x + 8, ly, w - 16, lh, line, &font_medium, UI_TEXT, GFX_LEFT);
#endif
        ly += lh;
        if (*p != '\n') {
            break;
        }
        p++;
    }
}

void ui_toast_at(const char *text, uint8_t colour, int y) {
    int w = gfx_text_width(text, &font_medium) + 16, h = 18;
    int x = (GFX_W - w) / 2;
    gfx_round_fill(x, y, w, h, colour);
    gfx_fill(x + 1, y + 1, w - 2, h - 2, UI_PANEL);
    gfx_text_box(x, y, w, h, text, &font_medium, colour, GFX_CENTRE);
}

void ui_progress_bar(int x, int y, int w, int permille) {
    permille = permille < 0 ? 0 : permille > 1000 ? 1000 : permille;
    gfx_rect(x, y, w, 12, UI_FRAME);
    gfx_fill(x + 2, y + 2, (w - 4) * permille / 1000, 8, UI_ACCENT);
}

void ui_progress_box(const char *title, int permille, const char *hint) {
    int x = (GFX_W - UI_PROGRESS_W) / 2, y = (GFX_H - UI_PROGRESS_H) / 2;
    gfx_fill(x, y, UI_PROGRESS_W, UI_PROGRESS_H, UI_PANEL);
    gfx_rect(x, y, UI_PROGRESS_W, UI_PROGRESS_H, UI_ACCENT);
    gfx_text_box(x, y + 8, UI_PROGRESS_W, 16, title, &font_medium, UI_TEXT, GFX_CENTRE);
    if (permille >= 0) {
        ui_progress_bar(x + 16, y + 34, UI_PROGRESS_W - 32, permille);
        if (hint) gfx_text_box(x, y + 48, UI_PROGRESS_W, 12, hint, &font_small, UI_MUTED, GFX_CENTRE);
    }
}

char *ui_fmt_fixed(char *out, int32_t v, uint8_t decimals) {
    char tmp[12];
    int n = 0;
    uint32_t u = v < 0 ? 0U - (uint32_t)v : (uint32_t)v;
    do {
        tmp[n++] = (char)('0' + u % 10);
        u /= 10;
    } while (u || n <= decimals);
    char *o = out;
    if (v < 0) {
        *o++ = '-';
    }
    while (n--) {
        *o++ = tmp[n];
        if (n == decimals && decimals) {
            *o++ = '.';
        }
    }
    *o = 0;
    return out;
}

static char *fmt_si(char *out, float v, const char *unit, bool trim, int digits);

char *ui_fmt_si(char *out, float v, const char *unit) { return fmt_si(out, v, unit, false, 4); }
char *ui_fmt_si3(char *out, float v, const char *unit) { return fmt_si(out, v, unit, false, 3); }
char *ui_fmt_si_short(char *out, float v, const char *unit) { return fmt_si(out, v, unit, true, 4); }

static char *fmt_si(char *out, float v, const char *unit, bool trim, int digits) {
    static const char *const prefixes[] = {"p", "n", UI_MICRO, "m", "", "k", "M", "G"};
    char *o = out;
    float a = v < 0 ? -v : v;
    if (v < 0) {
        *o++ = '-';
    }
    int p = 0;  // a = mant * 10^p, mant 1000-9999
    if (a < 1e-12f) {
        a = 0;
        p = -3;
    } else {
        while (a >= 10000.0f && p < 40) {
            a /= 10.0f;
            p++;
        }
        while (a < 1000.0f && p > -40) {
            a *= 10.0f;
            p--;
        }
    }
    uint32_t mant = digits == 3 ? (uint32_t)(a / 10.0f + 0.5f) * 10U : (uint32_t)(a + 0.5f);
    if (mant >= 10000) {
        mant /= 10;
        p++;
    }
    int e = p + 3, k = (e >= 0 ? e : e - 2) / 3;  // leading digit's power of ten; prefix group, floored
    if (k < -4) {
        k = -4;
    } else if (k > 3) {
        k = 3;
    }
    int ints = e - 3 * k + 1;  // integer digits, 1-3 within the prefix range
    if (ints < 1 || ints > 3) {
        ints = 1;
    }
    char d[4] = {(char)('0' + mant / 1000), (char)('0' + mant / 100 % 10), (char)('0' + mant / 10 % 10),
                 (char)('0' + mant % 10)};
    int last = digits - 1;  // last digit written
    while (trim && last >= ints && d[last] == '0') {
        last--;
    }
    for (int i = 0; i <= last; i++) {
        if (i == ints) {
            *o++ = '.';
        }
        *o++ = d[i];
    }
    for (const char *s = prefixes[k + 4]; *s; s++) {
        *o++ = *s;
    }
    for (const char *s = unit; s && *s; s++) {
        *o++ = *s;
    }
    *o = 0;
    return out;
}

static uint32_t mag(int32_t v) { return v < 0 ? 0U - (uint32_t)v : (uint32_t)v; }

// What a step of digit D is worth
static int32_t place(const ui_numedit_t *e, int d) { return e->decimals == UI_NUM_HEX ? 1 << 4 * d : pow10[d]; }

// Index of the leading digit of U (0 for 0-9)
static int lead(const ui_numedit_t *e, uint32_t u) {
    int t = 0;
    while (t < (e->decimals == UI_NUM_HEX ? 7 : 9) && u >= (uint32_t)place(e, t + 1)) {
        t++;
    }
    return t;
}

// Highest digit the cursor may reach: one the limits can still change
static int reach(const ui_numedit_t *e) {
    uint32_t a = mag(e->min), b = mag(e->max);
    int t = lead(e, a > b ? a : b);
    return t < e->digits - 1 ? t : e->digits - 1;
}

// One below the leading digit, so a step moves the value by about a tenth (480 mV: 10 mV, never past 0);
// from 0, two below the limits' leading digit
static void start_cursor(ui_numedit_t *e) {
    int c = e->value ? lead(e, mag(e->value)) - 1 : reach(e) - 2;
    int r = reach(e);
    e->cursor = (uint8_t)(c < 0 ? 0 : c > r ? r : c);
}

void ui_numedit_begin(ui_numedit_t *e, int32_t value, int32_t min, int32_t max, uint8_t decimals,
                      uint8_t digits, const char *unit) {
    e->value = e->start = value;
    e->min = min;
    e->max = max;
    e->decimals = decimals;
    e->digits = digits > 10 ? 10 : digits < 1 ? 1 : digits;  // pow10[]'s
    e->unit = unit;
    e->grid = false;
    e->quantum = 0;
    start_cursor(e);
}

// The lowest digit that still means something: 10^d <= quantum < 10^(d+1)
static int low_digit(const ui_numedit_t *e) {
    int d = 0;
    while (d < 9 && e->quantum >= pow10[d + 1]) d++;
    return d;
}

void ui_numedit_quantum(ui_numedit_t *e, int32_t q) {
    e->quantum = q > 0 ? q : 0;
    int d = low_digit(e), r = reach(e);
    if (e->cursor < d) e->cursor = (uint8_t)(d > r ? r : d);
}

static int32_t step_of(const ui_numedit_t *e) {
    return place(e, e->cursor) < e->quantum ? e->quantum : place(e, e->cursor);
}

static int32_t clamp(int64_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : v > hi ? hi : (int32_t)v;
}

void ui_numedit_grid(ui_numedit_t *e) { e->grid = true; }

int32_t ui_grid_step(int32_t v, int dir, int32_t min, int32_t max) {
    int64_t p = 1, n;
    while (p * 10 <= v) p *= 10;  // the decade: 10^floor(log10 v), 1 below 10
    if (v < 1) n = dir > 0 ? 1 : v;
    else if (dir > 0) n = (v / p + 1) * p;
    else if (v % p) n = v / p * p;
    else n = v / p == 1 ? p / 10 * 9 : (v / p - 1) * p;  // below 1 x 10^n is 9 x 10^(n-1); at 1, 0 (clamped)
    return clamp(n, min, max);
}

SLOW int ui_numedit_key(ui_numedit_t *e, int key) {
    int32_t old = e->value;
    if (e->grid) {
        if (key == KEY_UP || key == KEY_DOWN) {
            e->value = ui_grid_step(e->value, key == KEY_UP ? 1 : -1, e->min, e->max);
            return e->value != old ? UI_EDIT_CHANGED : UI_EDIT_NONE;
        }
        if (key == KEY_LEFT || key == KEY_RIGHT) {  // a decade: Left x10, Right /10 (owner, 2026-12-01)
            e->value = clamp(key == KEY_LEFT ? (int64_t)e->value * 10 : e->value / 10, e->min, e->max);
            return e->value != old ? UI_EDIT_CHANGED : UI_EDIT_NONE;
        }
        if (key == KEY_F2) {
            e->grid = false;  // the digits: this press only shows the cursor, one below the value's leading digit
            start_cursor(e);
            return UI_EDIT_CHANGED;
        }
    }
    switch (key) {
    case KEY_LEFT:  // the cursor moves the way the key points: Left to the more significant digit
        if (e->cursor < reach(e)) {
            e->cursor++;
            return UI_EDIT_CHANGED;
        }
        return UI_EDIT_NONE;
    case KEY_RIGHT:
        if (e->cursor > low_digit(e)) {
            e->cursor--;
            return UI_EDIT_CHANGED;
        }
        return UI_EDIT_NONE;
    case KEY_UP:
        e->value = clamp((int64_t)e->value + step_of(e), e->min, e->max);
        break;
    case KEY_DOWN:
        e->value = clamp((int64_t)e->value - step_of(e), e->min, e->max);
        break;
    case KEY_F2:
        if (e->min < 0) {
            e->value = clamp(-(int64_t)e->value, e->min, e->max);
        }
        break;
    case KEY_F1:
        return UI_EDIT_DONE;
    case KEY_F4:
    case KEY_BACK:
        e->value = e->start;
        return UI_EDIT_CANCEL;
    default:
        return UI_EDIT_NONE;
    }
    return e->value != old ? UI_EDIT_CHANGED : UI_EDIT_NONE;
}

int ui_numedit_draw(const ui_numedit_t *e, int x, int y, int w, int h, const gfx_font_t *f) {
    int cw = gfx_char_width('0', f), ty = y + (h - f->height) / 2;
    int r = x + w;
    if (e->unit) {
        r -= gfx_text_width(e->unit, f);
        gfx_text(r, ty, e->unit, f, UI_MUTED);
        r -= 2;
    }
    uint32_t u = e->value < 0 ? 0U - (uint32_t)e->value : (uint32_t)e->value;
    bool hex = e->decimals == UI_NUM_HEX;
    uint32_t base = hex ? 16U : 10U;
    int top = 0;  // most significant non-zero digit, at least the units digit
    for (int i = 0; i < e->digits; i++) {
        if ((u / (uint32_t)place(e, i)) % base) {
            top = i;
        }
    }
    if (top < e->decimals) {
        top = hex ? e->digits - 1 : e->decimals;
    }
    int lead = e->grid || e->cursor < top ? top : e->cursor, left = r;  // zeros left of both: not drawn (owner)
    for (int i = 0; i < e->digits; i++) {
        if (i == e->decimals && e->decimals) {
            r -= gfx_char_width('.', f);
            gfx_text(r, ty, ".", f, UI_TEXT);
        }
        r -= cw;
        if (i > lead) continue;
        left = r;
        char d[2] = {"0123456789ABCDEF"[(u / (uint32_t)place(e, i)) % base], 0};
        if (i == e->cursor && !e->grid) {
            gfx_fill(r, y + 1, cw, h - 2, UI_ACCENT);
            gfx_text(r, ty, d, f, UI_BLACK);
        } else {
            gfx_text(r, ty, d, f, i > top ? UI_MUTED : UI_TEXT);  // a zero the cursor stands left of: muted
        }
    }
    if (hex) {
        left -= 2 * cw;
        gfx_text(left, ty, "0x", f, UI_TEXT);
    }
    if (e->min < 0) {  // the sign beside the first digit shown
        left -= gfx_char_width('+', f);
        gfx_text(left, ty, e->value < 0 ? "-" : "+", f, UI_TEXT);
    }
    return left;
}

void ui_numedit_keys(const ui_numedit_t *e, ui_key_t keys[4]) {
    keys[0] = (ui_key_t){"Apply", "OK", UI_GREEN, true};
    keys[1] = e->grid ? (ui_key_t){"Edit", "Digits", 0, true}
              : e->min < 0 ? (ui_key_t){"Sign", UI_PLUSMINUS, 0, true} : (ui_key_t){0};
    keys[2] = e->grid ? (ui_key_t){"Steps", UI_ARROW_UP UI_ARROW_DOWN " " UI_ARROW_LEFT UI_ARROW_RIGHT, 0, false}
                      : (ui_key_t){"Adjust", UI_ARROW_LEFT UI_ARROW_RIGHT " " UI_ARROW_UP UI_ARROW_DOWN, 0, false};
    keys[3] = (ui_key_t){"Discard", "Cancel", 0, true};
}
