#include "meter_screen.h"

#include <string.h>

#include "../battest.h"
#include "../meteralarm.h"

// Rows below the status bar: the state row (CURRENT and its jack; HOLD, REL, auto hold, live), the digits with the unit
// column at their right, Min/Avg/Max, the trend when shown, the soft keys
#define STATE_Y 21
#define STATE_H 16
#define DIGITS_Y 40
#define TREND_DIGITS_H 70
#define BIG_DIGITS_END 154  // the big view: the digits are centred down to here
#define BIG_UNIT_Y 160      // the unit's capitals are 21 rows tall, the micro sign reaches 6 further down
#define BIG_STATS_Y 190     // the text's top; the capitals end 7 rows above the soft keys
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

static bool in_alarm(const ui_meter_view_t *v) { return v->alarm == METERALARM_HIGH || v->alarm == METERALARM_LOW; }

// The digits' and unit's: the voltage warning's first, then the limit alarm's, then the current functions' red
static uint8_t reading_colour(const ui_meter_view_t *v) {
    return v->hv && v->hv_colour ? v->hv_colour : in_alarm(v) ? UI_ACCENT : v->current ? UI_RED : UI_TEXT;
}

// The limit alarm's tag between X and RIGHT, shorter where the bar is full: ALARM while it watches, muted and in
// brackets while paused, lit with the limit passed
static void alarm_tag(const ui_meter_view_t *v, int x, int right) {
    static const char *const texts[][2] = {{"", ""}, {"(ALARM)", "(AL)"}, {"ALARM", "AL"}, {"ALARM HI", "HI"}, {"ALARM LO", "LO"}};
    if (v->alarm == METERALARM_IDLE || v->alarm > METERALARM_LOW) return;
    const char *const *t = texts[v->alarm];
    int room = right - x - (in_alarm(v) ? 8 : 2);  // a lit tag has a border
    int k = gfx_text_width(t[0], &font_small) > room;
    if (k && gfx_text_width(t[1], &font_small) > room) return;
    if (in_alarm(v)) {
        ui_tag(x, 1, 17, t[k], &font_small, v->current ? UI_WHITE : UI_ACCENT, UI_BLACK);
    } else {
        gfx_text(x, ui_readout_y(0), t[k], &font_small, v->current ? UI_WHITE : v->alarm == METERALARM_PAUSED ? UI_MUTED : UI_TEXT);
    }
}

static void status_bar(const ui_meter_view_t *v) {
    uint8_t text = v->current ? UI_WHITE : UI_TEXT;  // current mode: the whole bar red, nobody can miss it
    gfx_fill(0, 0, GFX_W, UI_STATUS_H - 1, v->current ? UI_RED : UI_BG);
    gfx_hline(0, UI_STATUS_H - 1, GFX_W, UI_FRAME);
    int x = ui_tag(2, 1, 17, v->func, &font_small, v->current ? UI_WHITE : UI_CH1,
                   v->current ? UI_RED : UI_BLACK) + 6;
    if (v->have_frame && v->ranged) {
        const char *manual = v->rec && v->alarm ? "MAN" : "MANUAL";  // both tags after it: no room for the word
        x = gfx_text(x, ui_readout_y(0), v->autorange ? "AUTO" : manual, &font_small,
                     v->autorange || v->current ? text : UI_ACCENT) + 6;
    }
    if (v->have_frame && v->range[0]) x = gfx_text(x, ui_readout_y(0), v->range, &font_small, text) + 6;
    if (v->rec) x = ui_tag(x, 1, 17, "REC", &font_small, v->current ? UI_WHITE : UI_RED, v->current ? UI_RED : UI_WHITE) + 4;

    int r = GFX_W - 2 - 17, sy = ui_readout_y(0);
    if (v->current && v->battery_low) gfx_round_fill(r - 2, 3, 21, 13, UI_BG);  // the red icon on the bar's usual colour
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
    alarm_tag(v, x, r);
}

// The state row's layout. Fitted before it is drawn, so meter_ui.c can ask what it shows
typedef struct {
    const gfx_font_t *f, *head, *loop_f, *live_f;  // the tags and what follows; CURRENT and the jack; the loop's text; LIVE
    const char *tag, *loop;               // HOLD or AUTO HOLD, NULL for none; the loop's text, or its end that fits
    int head_gap, gap, x, right;          // X: after the tags; RIGHT: where the items at the right begin
    bool ref, live;
} row_t;

static void row_fit(const ui_meter_view_t *v, row_t *r) {
    memset(r, 0, sizeof *r);
    r->tag = v->hold ? "HOLD" : v->held || v->autohold ? "AUTO HOLD" : NULL;
    bool tight = v->current && r->tag && (v->rel || v->loop[0]);  // all in 12 px, closer together
    r->f = v->current ? &font_small : &font_medium;
    r->head = tight ? &font_small : &font_medium;
    r->gap = tight ? 4 : v->current ? 6 : 8;
    r->head_gap = tight ? 6 : 8;
    int x = MARGIN, right = GFX_W - MARGIN;
    if (v->current) x += gfx_text_width("CURRENT", r->head) + r->head_gap;
    if (v->current && v->jack) x += gfx_text_width(v->jack, r->head) + r->gap;
    if (r->tag) x += gfx_text_width(r->tag, r->f) + (v->hold || v->held ? 6 : 0) + r->gap;
    if (v->rel) x += gfx_text_width("REL", r->f) + 6 + (tight ? 4 : 6);
    r->x = x;

    if (v->hv) right -= STATE_H + STATE_H / 4 + 6;
    if (v->clamp[0]) right -= gfx_text_width(v->clamp, &font_medium) + 8;
    r->loop_f = r->tag || v->rel ? &font_small : &font_medium;
    for (r->loop = v->loop; gfx_text_width(r->loop, r->loop_f) > right - x;) {  // too wide: without its first parts (the state stays)
        const char *next = strchr(r->loop, ' ');
        r->loop = next ? next + 1 : "";
    }
    if (r->loop[0]) right -= gfx_text_width(r->loop, r->loop_f) + 8;
    const char *last = v->note ? v->note : v->dbm;
    if (last[0]) right -= gfx_text_width(last, &font_medium) + 8;
    r->right = right;

    int w = 0;
    r->live_f = r->f;
    for (int i = 0; v->live[0] && !r->live && i < 2; i++) {  // else in the small font
        if (i) r->live_f = &font_small;
        // Room for a sign it may get: noise about zero doesn't make it come and go
        w = gfx_text_width("LIVE", r->live_f) + 5 + gfx_text_width(v->live, r->live_f) + (v->live[0] == '-' ? 0 : gfx_text_width("-", r->live_f));
        r->live = x + w <= right;
    }
    // The reference goes before the live reading: it is known, and the tag stays
    r->ref = v->rel && x + gfx_text_width(v->rel_ref, r->f) + (r->live ? r->gap + w : 0) <= right;
}

bool ui_meter_shows_live(const ui_meter_view_t *v) {
    row_t r;
    row_fit(v, &r);
    return r.live;
}

static int text_right(int right, int y, const char *s, const gfx_font_t *f, uint8_t c) {  // returns its left end
    right -= gfx_text_width(s, f);
    gfx_text(right, y, s, f, c);
    return right;
}

// What changes the reading's meaning, next to it: CURRENT and the jack to use, HOLD or auto hold, REL and its reference,
// the live reading beside a held one. At the right the clamp, loop or dBm, and the alarm's limits where there is room
static void state_row(const ui_meter_view_t *v) {
    row_t r;
    row_fit(v, &r);
    const gfx_font_t *f = r.f;
    int ty = gfx_text_top(STATE_Y, STATE_H, &font_medium), fy = gfx_text_top(STATE_Y, STATE_H, f), hy = gfx_text_top(STATE_Y, STATE_H, r.head);
    int x = MARGIN, right = GFX_W - MARGIN;
    if (v->hv) {  // the high-voltage mark at the right, before anything else: the leads carry it in any state
        right -= STATE_H + STATE_H / 4;
        ui_hv_mark(right, STATE_Y, STATE_H);
        right -= 6;
    }
    if (v->clamp[0]) right = text_right(right, ty, v->clamp, &font_medium, UI_CH1) - 8;  // the pill's yellow: CLAMP DC and it belong together
    if (r.loop[0]) right = text_right(right, gfx_text_top(STATE_Y, STATE_H, r.loop_f), r.loop, r.loop_f, UI_TEXT) - 8;
    if (v->note) text_right(right, ty, v->note, &font_medium, v->note_colour ? v->note_colour : UI_ACCENT);
    else if (v->dbm[0]) text_right(right, ty, v->dbm, &font_medium, UI_TEXT);  // AC volts as power (OpenOSC's dBm line; Meter > dBm)

    if (v->current) {
        x = gfx_text(x, hy, "CURRENT", r.head, UI_RED) + r.head_gap;
        if (v->jack) x = gfx_text(x, hy, v->jack, r.head, UI_TEXT) + r.gap;
    }
    if (v->hold || v->held) x = ui_tag(x, STATE_Y, STATE_H, r.tag, f, UI_RED, UI_WHITE) + r.gap;  // as the scope's STOP
    else if (r.tag) x = gfx_text(x, fy, r.tag, f, UI_MUTED) + r.gap;  // armed: waiting for a steady reading
    if (v->rel) ui_tag(x, STATE_Y, STATE_H, "REL", f, UI_VIOLET, UI_BLACK);
    x = r.x;
    if (r.ref) x = gfx_text(x, fy, v->rel_ref, f, UI_TEXT) + r.gap;
    if (r.live) {
        int ly = gfx_text_top(STATE_Y, STATE_H, r.live_f);
        x = gfx_text(x, ly, "LIVE", r.live_f, UI_MUTED) + 5;
        x = gfx_text(x, ly, v->live, r.live_f, UI_TEXT) + r.gap;
    }
    // Over the trend not beside another value: the colour runs
    bool runs = v->big || (!v->rel && !v->clamp[0] && !v->loop[0] && !v->dbm[0]);
    if (v->limits[0] && runs && x + gfx_text_width(v->limits, f) <= r.right) {
        text_right(r.right, fy, v->limits, f, in_alarm(v) ? UI_ACCENT : v->alarm == METERALARM_PAUSED ? UI_MUTED : UI_TEXT);
    }
}

// The unit with the widest prefix of its family at 2x ("mV" for volts, "MHz" for frequency): the trend view's unit
// column, so the digits keep their place when the prefix changes
static int unit_column(const char *unit) {
    const char *u = unit;
    if (u[0] && u[1] && (u[0] == 'p' || u[0] == 'n' || u[0] == 'm' || u[0] == 'k' || u[0] == 'M' || u[0] == UI_MICRO[0])) u++;
    return gfx_text_width("M", &font_plex_unit) + gfx_text_width(u, &font_plex_unit);
}

// The font the unit is drawn in: Plex 30, or Helvetica 14 for a loop's unit it lacks (%, °F, psi)
static const gfx_font_t *unit_font(const char *u) {
    for (; *u; u++) {
        if (!strchr(font_plex_unit.chars, *u)) return &font_medium;
    }
    return &font_plex_unit;
}

static void unit(const ui_meter_view_t *v, int y) {  // right-aligned, Y its top
    if (!v->have || !v->unit[0]) return;
    const gfx_font_t *f = unit_font(v->unit);
    int uw = gfx_text_width(v->unit, f);
    gfx_text(GFX_W - MARGIN - uw, y + font_plex_unit.ascent - f->ascent, v->unit, f, reading_colour(v));  // on Plex's baseline
}

// The digits centred in the space below the state row (BOTTOM: its end): across the width in the big view (the unit is
// placed by the caller), beside a unit column on their baseline in the trend view. Returns the digits' bottom.
static int reading(const ui_meter_view_t *v, int bottom) {
    int w = GFX_W - 2 * MARGIN - (v->big ? 0 : unit_column(v->unit) + 6), h = bottom - DIGITS_Y;
    uint8_t c = v->have ? reading_colour(v) : v->current ? UI_RED : UI_MUTED;
    int dh = ui_meter_digits(MARGIN, DIGITS_Y, w, h, v->have ? v->reading : "----", c);
    if (!v->big) unit(v, DIGITS_Y + (h + dh) / 2 - font_plex_unit.ascent);  // on the digits' baseline
    return DIGITS_Y + (h + dh) / 2;
}

// Min, average and max at fixed places in one font, whatever the function and the values; in the trend view N too, the
// readings' count, for which 14 px has no room. A value is at most 56 px wide at 14, 50 at 12 (meter_ui.c stat)
static void stats(const ui_meter_view_t *v, int y) {
    static const char *const labels[4] = {"MIN", "AVG", "MAX", "N"};
    static const int16_t places[2][4] = {{MARGIN, 90, 175, 264}, {MARGIN, 114, 220, 0}};
    char n[12];
    ui_fmt_fixed(n, (int32_t)(v->n > 999999 ? 999 : v->n > 99999 ? v->n / 1000 : v->n), 0);
    if (v->n > 99999) strcpy(n + 3, "k");
    const char *const values[4] = {v->min, v->avg, v->max, n};
    const gfx_font_t *f = v->big ? &font_medium : &font_small;
    for (int i = 0; i < (v->big ? 3 : 4); i++) {
        int x = gfx_text(places[v->big][i], y, labels[i], f, UI_MUTED) + (v->big ? 5 : 4);
        gfx_text(x, y, values[i], f, v->n ? UI_TEXT : UI_MUTED);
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

// --- the battery test: a battery with its bar, a face beside it, the voltage and a word under them. The picture alone
// says it, for someone who can't read yet.
#define CELL_X 34
#define CELL_Y 46
#define CELL_W 168
#define CELL_H 92
#define CELL_NUB_W 10
#define CELL_NUB_H 36
#define CELL_EDGE 4
#define FACE_X 266
#define FACE_Y (CELL_Y + CELL_H / 2)
#define FACE_R 40

static void disc(int cx, int cy, int r, uint8_t c) {
    int w = r;
    for (int y = 0; y <= r; y++) {
        while (w * w + y * y > r * r + r) w--;
        gfx_hline(cx - w, cy - y, 2 * w + 1, c);
        gfx_hline(cx - w, cy + y, 2 * w + 1, c);
    }
}

// MOOD: 1 happy, 0 neutral, -1 sad
static void face(int mood, uint8_t c) {
    disc(FACE_X, FACE_Y, FACE_R, c);
    disc(FACE_X - 14, FACE_Y - 11, 5, UI_BLACK);
    disc(FACE_X + 14, FACE_Y - 11, 5, UI_BLACK);
    for (int dx = -20; dx <= 20; dx++) {
        gfx_vline(FACE_X + dx, FACE_Y + 16 + mood * (6 - dx * dx / 30), 4, UI_BLACK);
    }
}

// The outline, its + end at the right, or at the left when REVERSED
static void cell(uint8_t c, bool reversed) {
    gfx_round_fill(CELL_X, CELL_Y, CELL_W, CELL_H, c);
    gfx_fill(CELL_X + CELL_EDGE, CELL_Y + CELL_EDGE, CELL_W - 2 * CELL_EDGE, CELL_H - 2 * CELL_EDGE, UI_BG);
    gfx_fill(reversed ? CELL_X - CELL_NUB_W : CELL_X + CELL_W, FACE_Y - CELL_NUB_H / 2, CELL_NUB_W, CELL_NUB_H, c);
}

static void sign(int cx, bool plus, uint8_t c) {
    gfx_fill(cx - 10, FACE_Y - 2, 21, 5, c);
    if (plus) gfx_fill(cx - 2, FACE_Y - 10, 5, 21, c);
}

// An arrow 60 long between the signs, pointing right (DIR 1) or left
static void arrow(int y, int dir, uint8_t c) {
    int cx = CELL_X + CELL_W / 2, tip = cx + dir * 30;
    gfx_fill(cx - 24, y - 2, 49, 5, c);
    for (int i = 0; i <= 10; i++) gfx_vline(tip - dir * i, y - i, 2 * i + 1, c);
}

static void battery_test(const ui_meter_view_t *v) {
    static const char *const words[] = {"Connect a battery", "Empty", "Getting low", "Good", "Can't tell",
                                        "Voltage too high", "Turn the battery around"};
    enum battest_state s = (enum battest_state)(v->batt - 1);
    if (s > BATTEST_REVERSED) return;
    const int left = CELL_X + 28, right = CELL_X + CELL_W - 28;
    if (s == BATTEST_WAIT) {  // where the leads go: red on +, the other on -
        cell(UI_MUTED, false);
        sign(left, false, UI_MUTED);
        sign(right, true, UI_RED);
        gfx_fill(CELL_X + CELL_W + CELL_NUB_W + 4, FACE_Y - 2, GFX_W - CELL_X - CELL_W - CELL_NUB_W - 4, 5, UI_RED);
        gfx_fill(0, FACE_Y - 2, CELL_X - 4, 5, UI_MUTED);
    } else if (s == BATTEST_REVERSED) {
        cell(UI_TEXT, true);
        sign(left, true, UI_RED);
        sign(right, false, UI_TEXT);
        arrow(FACE_Y - 14, 1, UI_ACCENT);
        arrow(FACE_Y + 14, -1, UI_ACCENT);
    } else if (s == BATTEST_UNSURE) {  // the voltage alone: no colour, no face
        cell(UI_TEXT, false);
        int w = gfx_text_width("?", &font_medium) * 4;
        gfx_text_scaled(CELL_X + (CELL_W - w) / 2, FACE_Y - font_medium.height * 2, "?", &font_medium, UI_TEXT, 4);
    } else if (s == BATTEST_HIGH) {
        cell(UI_RED, false);
        for (int i = -24; i <= 24; i++) {  // crossed out
            gfx_hline(CELL_X + CELL_W / 2 + i - 4, FACE_Y + i, 9, UI_RED);
            gfx_hline(CELL_X + CELL_W / 2 - i - 4, FACE_Y + i, 9, UI_RED);
        }
        ui_hv_mark(FACE_X - 40, FACE_Y - 34, 64);
    } else {
        uint8_t c = s == BATTEST_GOOD ? UI_GREEN : s == BATTEST_LOW ? UI_CH1 : UI_RED;  // as the scope's own battery icon
        const int in = CELL_EDGE + 4;
        cell(UI_TEXT, false);
        gfx_fill(CELL_X + in, CELL_Y + in, (CELL_W - 2 * in) * v->batt_percent / 100, CELL_H - 2 * in, c);
        face(s == BATTEST_GOOD ? 1 : s == BATTEST_LOW ? 0 : -1, c);
    }
    gfx_text_box(0, 154, GFX_W, 18, words[s], &font_medium, UI_TEXT, GFX_CENTRE);
    const char *kind = v->batt_kind ? v->batt_kind : "";  // "AA / AAA  1.58 V"
    int kw = kind[0] ? gfx_text_width(kind, &font_medium) + 12 : 0;
    int x = (GFX_W - kw - gfx_text_width(v->batt_volts, &font_medium)) / 2, y = gfx_text_top(176, 18, &font_medium);
    gfx_text(x, y, kind, &font_medium, UI_TEXT);
    gfx_text(x + kw, y, v->batt_volts, &font_medium, UI_MUTED);
}

void ui_meter_draw(const ui_meter_view_t *v) {
    gfx_clip_reset();
    gfx_clear(UI_BG);  // never 0: the FPGA layer stays hidden on this screen
    status_bar(v);
    state_row(v);
    if (v->batt) {
        battery_test(v);
    } else if (v->big) {  // the digits, the unit under their right end, Min/Avg/Max across the width under it
        int bottom = BIG_DIGITS_END - (v->debug ? DEBUG_H : 0);
        reading(v, bottom);
        if (v->debug) debug_line(v, bottom + 1);
        unit(v, BIG_UNIT_Y);
        stats(v, BIG_STATS_Y);
    } else {  // smaller digits, the Min/Avg/Max row under them, the trend down to the soft keys
        int y = DIGITS_Y + TREND_DIGITS_H;
        reading(v, y);
        y += 6;
        stats(v, y + font_medium.height - font_small.height);
        y += font_medium.height + 6;
        if (v->debug) {
            debug_line(v, y);
            y += DEBUG_H;
        }
        ui_trend(MARGIN, y, GFX_W - 2 * MARGIN, KEYS_Y - 5 - y, &v->trend, v->debug ? 300 : 600);  // the raw frame takes 800 runs
    }
    ui_key_t k[4];
    for (int i = 0; i < 4; i++) {
        k[i] = (ui_key_t){v->key_title[i], v->key_value[i], 0, v->key_title[i] != 0};
    }
    ui_softkeys(k, KEYS_Y, KEYS_H, v->key_sel);
    if (v->toast[0]) {
        ui_toast_at(v->toast, UI_ACCENT, v->big ? BIG_STATS_Y - 18 - 6 : KEYS_Y - 18 - 4);  // clear of the digits and Min/Avg/Max
    }
}
