#include "meter_screen.h"

// Rows below the status bar: the state row (HOLD, REL, auto hold; CURRENT and its jack), the digits with the unit
// column at their right, Min/Avg/Max, the trend when shown, the soft keys
#define STATE_Y 21
#define STATE_H 16
#define DIGITS_Y 40
#define TREND_DIGITS_H 70
#define KEYS_H UI_KEYS_H  // OpenOSC's cards, as the other screens
#define KEYS_Y UI_KEYS_Y
#define MARGIN 8
#define DEBUG_H 12

static bool is_ohm(const char *s) {
    return (s[0] == 'O' && s[1] == 'H' && s[2] == 'M') || ((uint8_t)s[0] == 0xCE && (uint8_t)s[1] == 0xA9);
}

void ui_meter_text(char *out, int cap, const char *in) {
    int k = 0;
    for (const char *s = in ? in : ""; *s && k + 1 < cap; s++) {
        if (is_ohm(s)) {
            out[k++] = UI_OHM[0];
            s += s[0] == 'O' ? 2 : 1;
        } else if (s[0] == 'u' && (s[1] == 'F' || s[1] == 'A' || s[1] == 'V' || is_ohm(s + 1))) {
            out[k++] = UI_MICRO[0];
        } else {
            out[k++] = *s;
        }
    }
    if (cap > 0) {
        out[k] = 0;
    }
}

int ui_meter_permille(float value, const char *label) {
    if (!label) {
        return -1;
    }
    float fs = 0;
    const char *s = label;
    while (*s >= '0' && *s <= '9') {
        fs = fs * 10.0f + (float)(*s++ - '0');
    }
    switch (*s) {
    case 'p': fs *= 1e-12f; break;
    case 'n': fs *= 1e-9f; break;
    case 'u': fs *= 1e-6f; break;
    case 'm': fs *= 1e-3f; break;
    case 'k': fs *= 1e3f; break;
    case 'M': fs *= 1e6f; break;
    default: break;
    }
    float a = value < 0 ? -value : value;
    if (fs <= 0 || !(a >= 0)) {
        return -1;
    }
    return a >= fs ? 1000 : (int)(a / fs * 1000.0f + 0.5f);
}

static void status_bar(const ui_meter_view_t *v) {
    uint8_t text = v->current ? UI_WHITE : UI_TEXT;  // current mode: the whole bar red, nobody can miss it
    gfx_fill(0, 0, GFX_W, UI_STATUS_H - 1, v->current ? UI_RED : UI_BG);
    gfx_hline(0, UI_STATUS_H - 1, GFX_W, UI_FRAME);
    int x = ui_tag(2, 1, 17, v->func, &font_small, v->current ? UI_WHITE : UI_CH1,
                   v->current ? UI_RED : UI_BLACK) + 6;
    if (v->have_frame && v->ranged) {
        x = gfx_text(x, ui_readout_y(0), v->autorange ? "AUTO" : "MANUAL", &font_small,
                     v->autorange || v->current ? text : UI_ACCENT) + 6;
    }
    if (v->have_frame && v->range[0]) x = gfx_text(x, ui_readout_y(0), v->range, &font_small, text) + 6;
    if (v->rec) ui_tag(x, 1, 17, "REC", &font_small, v->current ? UI_WHITE : UI_RED, v->current ? UI_RED : UI_WHITE);

    int r = GFX_W - 2 - 17, sy = ui_readout_y(0);
    ui_battery(r, 5, v->battery, v->battery_low, v->battery_charging);
    r = ui_link_marks(ui_battery_text(r, v->battery, text), v->usb, v->ble) - 2;
    // The meter chip's link only when it is not up (owner: an OK link says nothing)
    static const char *const links[] = {"STARTING", "", "STALLED", "NO LINK"};
    const char *ln = links[v->link & 3];
    if (v->link == UI_LINK_DOWN) {
        r -= gfx_text_width(ln, &font_small) + 6;
        ui_tag(r, 4, 11, ln, &font_small, v->current ? UI_WHITE : UI_RED, v->current ? UI_RED : UI_WHITE);
    } else if (v->link != UI_LINK_OK) {
        r -= gfx_text_width(ln, &font_small);
        gfx_text(r, sy, ln, &font_small, v->current ? UI_WHITE : UI_ACCENT);
    }
}

// What changes the reading's meaning, next to it: HOLD or auto hold, REL and its reference; in current mode the
// jack to use instead (the status bar is red)
static void state_row(const ui_meter_view_t *v) {
    int ty = gfx_text_top(STATE_Y, STATE_H, &font_medium);
    int x = MARGIN, right = GFX_W - MARGIN;
    if (v->hv) {  // the high-voltage mark at the right, before anything else: the leads carry it in any state
        right -= STATE_H + STATE_H / 4;
        ui_hv_mark(right, STATE_Y, STATE_H);
        right -= 6;
    }
    if (v->current) {
        x = gfx_text(x, ty, "CURRENT", &font_medium, UI_RED) + 8;
        if (v->jack) gfx_text(x, ty, v->jack, &font_medium, UI_TEXT);
        return;
    }
    if (v->hold) {
        x = ui_tag(x, STATE_Y, STATE_H, "HOLD", &font_medium, UI_RED, UI_WHITE) + 8;  // as the scope's STOP
    } else if (v->held) {
        x = ui_tag(x, STATE_Y, STATE_H, "AUTO HOLD", &font_medium, UI_RED, UI_WHITE) + 8;
    } else if (v->autohold) {
        x = gfx_text(x, ty, "AUTO HOLD", &font_medium, UI_MUTED) + 8;  // armed: waiting for a steady reading
    }
    if (v->rel) {
        x = ui_tag(x, STATE_Y, STATE_H, "REL", &font_medium, UI_VIOLET, UI_BLACK) + 6;
        gfx_text(x, ty, v->rel_ref, &font_medium, UI_TEXT);
    }
    if (v->note) {  // right-aligned
        int w = gfx_text_width(v->note, &font_medium);
        gfx_text(right - w, ty, v->note, &font_medium, v->note_colour ? v->note_colour : UI_ACCENT);
    } else if (v->dbm[0]) {  // AC volts as power (OpenOSC's dBm line; Meter > dBm), right-aligned
        int w = gfx_text_width(v->dbm, &font_medium);
        gfx_text(right - w, ty, v->dbm, &font_medium, UI_TEXT);
    }
}

// The unit with the widest prefix of its family at 2x ("mV" for volts, "MHz" for frequency): the trend view's unit
// column, so the digits keep their place when the prefix changes
static int unit_column(const char *unit) {
    const char *u = unit;
    if (u[0] && u[1] && (u[0] == 'p' || u[0] == 'n' || u[0] == 'm' || u[0] == 'k' || u[0] == 'M' || u[0] == UI_MICRO[0])) u++;
    return gfx_text_width("M", &font_plex_unit) + gfx_text_width(u, &font_plex_unit);
}

static void unit(const ui_meter_view_t *v, int y) {  // right-aligned in Plex 30, Y its top
    if (!v->have || !v->unit[0]) return;
    int uw = gfx_text_width(v->unit, &font_plex_unit);
    uint8_t c = v->hv && v->hv_colour ? v->hv_colour : v->current ? UI_RED : UI_TEXT;
    gfx_text(GFX_W - MARGIN - uw, y, v->unit, &font_plex_unit, c);
}

// The digits centred in the space below the state row (BOTTOM: its end): across the width in the big view (the unit is
// placed by the caller), beside a unit column on their baseline in the trend view. Returns the digits' bottom.
static int reading(const ui_meter_view_t *v, int bottom) {
    int w = GFX_W - 2 * MARGIN - (v->big ? 0 : unit_column(v->unit) + 6), h = bottom - DIGITS_Y;
    uint8_t c = v->hv && v->hv_colour && v->have ? v->hv_colour : v->current ? UI_RED : v->have ? UI_TEXT : UI_MUTED;
    int dh = ui_meter_digits(MARGIN, DIGITS_Y, w, h, v->have ? v->reading : "----", c);
    if (!v->big) unit(v, DIGITS_Y + (h + dh) / 2 - font_plex_unit.ascent);  // on the digits' baseline
    return DIGITS_Y + (h + dh) / 2;
}

// Min, average and max: labels muted, both in the medium font. Y: the row's top; it is stats_h() tall.
static int stats_h(const ui_meter_view_t *v) { return (v->big ? 2 : 1) * font_medium.height; }

// Then the readings' count (N) when the row has room for it: placed at their widths, spread over the row
static void stats(const ui_meter_view_t *v, int y) {
    static const char *const labels[4] = {"MIN", "AVG", "MAX", "N"};
    char n[12];
    const char *const values[4] = {v->min, v->avg, v->max, ui_fmt_fixed(n, (int32_t)(v->n > 999999 ? 999999 : v->n), 0)};
    int room = GFX_W - 2 * MARGIN;  // the big view's unit sits at the row's right end
    if (v->big && v->have && v->unit[0]) room -= gfx_text_width(v->unit, &font_plex_unit) + 8;
    const gfx_font_t *f = &font_medium;
    int w[4], sum = 0, k = 4;
    for (int pass = 0; pass < 2; pass++, f = &font_small) {  // the small font when three don't fit at 14 px
        sum = 0, k = 4;
        for (int i = 0; i < 4; i++) {
            w[i] = gfx_text_width(labels[i], f) + 5 + gfx_text_width(values[i], f);
            sum += w[i];
        }
        if (sum + 3 * 12 > room) sum -= w[--k];  // no room for N: left out
        if (sum + 2 * 12 <= room) break;
    }
    int ty = y + stats_h(v) - f->height;
    int gap = k > 1 ? (room - sum) / (k - 1) : 0, x = MARGIN;
    if (gap > 40) gap = 40;  // short values stay together at the left
    for (int i = 0; i < k; i++) {
        int vx = gfx_text(x, ty, labels[i], f, UI_MUTED) + 5;  // label and value in one font
        gfx_text(vx, ty, values[i], f, v->n ? UI_TEXT : UI_MUTED);
        x += w[i] + gap;
    }
}

// The bargraph: |reading| against the range's full scale, ticks every tenth below it; red when over range (OL)
#define BAR_H 10
#define BAR_TICK_H 3
#define BAR_ROW_H (BAR_H + BAR_TICK_H + 4)
static void bargraph(const ui_meter_view_t *v, int y) {
    const int x = MARGIN, w = GFX_W - 2 * MARGIN;
    uint8_t c = v->ol || v->current ? UI_RED : UI_ACCENT;
    gfx_rect(x, y, w, BAR_H, UI_FRAME);
    int fill = (w - 4) * (v->bar < 0 ? 0 : v->bar > 1000 ? 1000 : v->bar) / 1000;
    if (fill > 0) gfx_fill(x + 2, y + 2, fill, BAR_H - 4, c);
    for (int i = 0; i <= 10; i++) {
        int tx = x + 2 + (w - 5) * i / 10;
        gfx_vline(tx, y + BAR_H + 1, i % 5 ? BAR_TICK_H - 1 : BAR_TICK_H, UI_MUTED);
    }
}

// Bring-up counters (debug only): frames, bad frames and the newest raw frame
static void debug_line(const ui_meter_view_t *v, int y) {
    char b[14];
    int x = gfx_text(MARGIN, y, "Frames ", &font_small, UI_MUTED);
    x = gfx_text(x, y, ui_fmt_fixed(b, (int32_t)v->frames, 0), &font_small, UI_TEXT);
    x = gfx_text(x, y, "  Bad ", &font_small, UI_MUTED);
    gfx_text(x, y, ui_fmt_fixed(b, (int32_t)v->bad, 0), &font_small, v->bad ? UI_RED : UI_TEXT);
    gfx_text_box(130, y, GFX_W - MARGIN - 130, 10, v->frame_hex, &font_small, UI_MUTED, GFX_RIGHT);
}

void ui_meter_draw(const ui_meter_view_t *v) {
    gfx_clip_reset();
    gfx_clear(UI_BG);  // never 0: the FPGA layer stays hidden on this screen
    status_bar(v);
    state_row(v);
    int stats_y;
    if (v->big) {  // the digits centred down to the Min/Avg/Max row over the soft keys (and the debug line)
        stats_y = KEYS_Y - 6 - stats_h(v);
        int bar_y = stats_y - 3 - BAR_ROW_H;
        int bottom = (v->bar >= 0 ? bar_y : stats_y) - 4 - (v->debug ? DEBUG_H : 0);
        int dy = reading(v, bottom);
        if (v->bar >= 0) bargraph(v, bar_y);
        if (v->debug) debug_line(v, bottom + 2);
        stats(v, stats_y);
        unit(v, (dy + KEYS_Y) / 2 - font_plex_unit.height / 2);  // centred between the digits and the soft keys
    } else {  // smaller digits, the Min/Avg/Max row under them, the trend down to the soft keys
        int y = DIGITS_Y + TREND_DIGITS_H;
        reading(v, y);
        stats_y = y + 6;
        stats(v, stats_y);
        y = stats_y + stats_h(v) + 6;
        if (v->bar >= 0) {
            bargraph(v, y);
            y += BAR_ROW_H;
        }
        if (v->debug) {
            debug_line(v, y);
            y += DEBUG_H;
        }
        ui_trend(MARGIN, y, GFX_W - 2 * MARGIN, KEYS_Y - 5 - y, &v->trend);
    }
    ui_key_t k[4];
    for (int i = 0; i < 4; i++) {
        k[i] = (ui_key_t){v->key_title[i], v->key_value[i], 0, v->key_title[i] != 0};
    }
    ui_softkeys(k, KEYS_Y, KEYS_H, v->key_sel);
    if (v->toast[0]) {
        ui_toast_at(v->toast, UI_ACCENT, v->big ? stats_y - 18 - 4 : KEYS_Y - 18 - 4);  // clear of Min/Avg/Max
    }
}
