#include "scope_keys.h"

#include "hot.h"
#include "keys.h"
#include "oscfmt.h"
#include "ui/menu_scope.h"
#include "ui/scope_screen.h"
#include "ui/widgets.h"
#include "vdiv.h"

#define COUNTS_PER_DIV 25
#define LEVEL_STEP 5       // Up/Down move the trigger level by 0.2 div (counts)
#define LEVEL_MULT_MAX 8   // a held Up/Down steps the level up to 8 times as far
#define POS_MAX 100        // channel position limit, counts (4 div)
#define STEP_MAX 25        // fastest position step: one division
#define DOUBLE_EVERY 4U    // auto-repeats per doubling of the step

static enum sk_focus focus = SK_TRIG, before = SK_TRIG;  // before: the mode the arrows return to from Analyze
static uint32_t scale_at[4];  // scale_due(): the last step per arrow
static uint8_t scale_seen;    // bit per arrow: scale_at[] holds its last step
static uint8_t sel = 1;
static struct sk_cursors cur = {false, 0, {100, 200}, {50, -50}};
static struct {  // what the last F1-F4 tap changed, so that a hold can take it back
    uint8_t key, prev, focus, line;
    bool run;  // the sweep's tap: running before it
} undo;

int sk_probe_idx(const struct scope_channel *c) { return c->probe >= 1000 ? 3 : c->probe >= 100 ? 2 : c->probe >= 10 ? 1 : 0; }
bool sk_vdiv_fine(const struct scope_channel *c) { return c->uv != vdiv_step_uv(c->range); }
const char *sk_vdiv_name(const struct scope_channel *c) {
    return sk_vdiv_fine(c) ? vdiv_name(sk_tip_uv(c)) : ui_vdiv_names[c->range + 3 * sk_probe_idx(c)];
}
int64_t sk_tip_uv(const struct scope_channel *c) { return (int64_t)c->uv * c->probe; }
long sk_range_tip_mv(const struct scope_channel *c) { return (long)scope_range_mv(c->range) * c->probe; }

SLOW bool sk_vdiv_step(int ch, bool up) {
    struct scope_channel c;
    scope_channel(ch, &c);
    uint32_t want = scope_vdiv_next(ch, up);
    return want != c.uv && scope_set_vdiv_uv(ch, want);
}

static bool ch2_on(void) {
    struct scope_channel c;
    scope_channel(2, &c);
    return c.on;
}

SLOW void sk_init(void) {
    focus = before = SK_TRIG;
    scale_seen = 0;
    sel = 1;
    undo.key = 0;
    cur = (struct sk_cursors){false, 0, {100, 200}, {50, -50}};
}

static void sync(void) {
    if (sel == 2 && !ch2_on()) sel = 1;
}

enum sk_focus sk_focus(void) { return focus; }

int sk_channel(void) {
    sync();
    return sel;
}

const struct sk_cursors *sk_cursors(void) { return &cur; }

const char *sk_cursor_name(void) {
    static const char *const names[6] = {"T1", "T2", "T1+2", "V1", "V2", "V1+2"};
    return names[cur.line % 6];
}

SLOW void sk_cursors_set(bool on) {
    cur.on = on;
    if (on && focus != SK_ANALYZE) {
        before = focus;
        focus = SK_ANALYZE;
        scale_seen = 0;
    } else if (!on && focus == SK_ANALYZE) {
        focus = before;
        scale_seen = 0;
    }
}

static void cat(char *t, size_t n, const char *a, const char *b, const char *c) {
    size_t o = 0;
    const char *p[3] = {a, b, c};
    for (int i = 0; i < 3; i++) {
        for (const char *s = p[i]; s && *s && o + 1 < n; s++) t[o++] = *s;
    }
    t[o] = 0;
}

// Steps for a press (REP 0) or the nth auto-repeat: 1, doubling every DOUBLE_EVERY repeats, up to a division
unsigned sk_step(unsigned rep) {
    unsigned s = 1U << (rep / DOUBLE_EVERY > 5U ? 5U : rep / DOUBLE_EVERY);
    return s > STEP_MAX ? STEP_MAX : s;
}

// A step that would cross zero stops there
static int to_zero(int at, int d) {
    if ((d > 1 || d < -1) && ((at < 0 && at + d > 0) || (at > 0 && at + d < 0))) return -at;
    return d;
}

static void say_div(char *t, size_t n, const char *label, int32_t hundredths, const char *tail) {
    char buf[16];
    ui_fmt_fixed(buf, hundredths, 2);
    char head[24];
    cat(head, sizeof head, label, " ", 0);
    char mid[24];
    cat(mid, sizeof mid, buf, "div", tail);  // as the menus' 2.00div
    cat(t, n, head, mid, 0);
}

static int32_t tref_columns(void) {
    enum scope_tref r = scope_tref();
    return r == SCOPE_TREF_LEFT ? SCOPE_TREF_COLUMNS : r == SCOPE_TREF_RIGHT ? -SCOPE_TREF_COLUMNS : 0;
}

// "centered", "at left" or "at right": where scope_hoff_home() puts the trigger point
static const char *home_text(void) {
    enum scope_tref r = scope_tref();
    return r == SCOPE_TREF_LEFT ? "at left" : r == SCOPE_TREF_RIGHT ? "at right" : "centered";
}

// Left moves the trigger point left of the centre (more of the record after it), Right right
static void hpos_key(int key, unsigned rep, char *t, size_t n) {
    const char *label = "Trig point";  // the same name in F2's and F3's modes
    if (scope_hoff_rolling()) {
        cat(t, n, "Roll: position fixed", 0, 0);
        return;
    }
    int step = (int)sk_step(rep);
    int32_t h = scope_hoff_setting();
    int32_t d = to_zero((int)(h - tref_columns()), key == KEY_LEFT ? step : -step);  // stops at its set place
    bool moved = scope_hoff_step(d);
    char tail[12];
    cat(tail, sizeof tail, moved ? "" : ", limit", 0, 0);
    if (scope_hoff_pending()) {
        char lab[20];
        cat(lab, sizeof lab, label, " at Run", 0);
        say_div(t, n, lab, scope_hoff() * 4, tail);
    } else {
        say_div(t, n, label, scope_hoff() * 4, tail);
    }
}

static void vpos_key(int key, unsigned rep, char *t, size_t n) {
    struct scope_channel c;
    scope_channel(sel, &c);
    int step = (int)sk_step(rep);
    int d = to_zero(c.pos, key == KEY_UP ? step : -step);
    int np = c.pos + d > POS_MAX ? POS_MAX : c.pos + d < -POS_MAX ? -POS_MAX : c.pos + d;
    char lab[8] = {'C', 'H', (char)('0' + sel), ' ', 'p', 'o', 's', 0};
    if (np == c.pos) {
        say_div(t, n, lab, np * 4, ", limit");
    } else if (!scope_set_pos(sel, np)) {
        cat(t, n, "Position: Run first", 0, 0);  // stopped, stock's record would not follow
    } else {
        say_div(t, n, lab, np * 4, "");
    }
}

static void level_key(int key, unsigned rep, char *t, size_t n) {
    struct scope_trigger tr;
    struct scope_channel src;
    scope_trigger(&tr);
    if (tr.gen) {
        cat(t, n, "Trigger source Gen: no level", 0, 0);
        return;
    }
    scope_channel(tr.source, &src);
    unsigned mult = sk_step(rep) > LEVEL_MULT_MAX ? LEVEL_MULT_MAX : sk_step(rep);
    // About 0.2 div of the V/div in whole counts of its range: LEVEL_STEP, fewer at a fine one, never under 2
    uint32_t range_uv = vdiv_step_uv(src.range), counts = (LEVEL_STEP * src.uv + range_uv / 2U) / range_uv;
    long long step = (long long)sk_range_tip_mv(&src) * 1000 * counts / COUNTS_PER_DIV * (long long)mult;  // uV
    if (step < 1) step = 1;
    // to the next multiple of the step, so levels stay on 0, 200 mV, 400 mV... (owner, 2026-11-30)
    long long v = tr.level_uv, k = v >= 0 ? v / step : -((-v + step - 1) / step);  // floor(v / step)
    long long next = key == KEY_UP ? (k + 1) * step : (v == k * step ? (k - 1) * step : k * step);
    scope_set_trigger_uv(next);  // no toast: the top bar shows the level (owner, 2026-12-05: toasts for info only)
}

// Stopped, the trigger's level has nothing to do: Up and Down go through the segments' triggers, Up to the later ones
SLOW static bool seg_key(int key, unsigned rep) {
    struct scope_segs s;
    scope_segs(&s);
    if (!s.shown) return false;
    int step = (int)sk_step(rep), i = s.shown + (key == KEY_UP ? step : -step);
    i = i < 1 ? 1 : i > s.held ? s.held : i;
    if (i != s.shown) scope_segment_show((unsigned)i, s.all);
    return true;
}

// Held arrows on Scale step once per 500 ms each (OpenOSC #280): a press always steps, the first repeat after a card
// switch passes at once (every change of focus clears scale_seen), a late repeat gives one step
#define SCALE_REPEAT_MS 500U

static bool scale_due(int key, unsigned rep, uint32_t now) {
    int i = key == KEY_UP ? 0 : key == KEY_DOWN ? 1 : key == KEY_LEFT ? 2 : 3;
    if (rep && (scale_seen & 1U << i) && now - scale_at[i] < SCALE_REPEAT_MS) return false;
    scale_at[i] = now;
    scale_seen |= (uint8_t)(1U << i);
    return true;
}

static void scale_key(int key, char *t, size_t n) {
    struct scope_channel c;
    scope_channel(sel, &c);
    char ch[5] = {'C', 'H', (char)('0' + sel), ' ', 0};
    if (key == KEY_UP || key == KEY_DOWN) {
        bool ok = sk_vdiv_step(sel, key == KEY_UP);
        scope_channel(sel, &c);
        if (!ok) cat(t, n, ch, sk_vdiv_name(&c), ", limit");  // F1 shows the V/div; only the limit is news
        return;
    }
    struct scope_info si;
    scope_info(&si);
    unsigned want = scope_timebase_next(key == KEY_RIGHT);
    bool ok = want != si.timebase && scope_set_timebase(want);
    scope_info(&si);
    if (!ok) cat(t, n, "Timebase ", sk_timebase_name(si.timebase), ", limit");  // F1 shows it
    else if (scope_timebase_waits()) cat(t, n, "Timebase ", sk_timebase_name(si.timebase), " at Run");
}

const char *sk_timebase_name(unsigned tb) {
    if (tb < scope_timebase_count()) return ui_timebase_names[tb];
    static char b[12];  // a fine one: "3.47us" -> "3.47µs"
    size_t o = 0;
    for (const char *s = scope_timebase_name_of(tb); *s && o + 1 < sizeof b; s++) b[o++] = *s == 'u' ? UI_MICRO[0] : *s;
    b[o] = '\0';
    return b;
}

// Time lines move with Left/Right, voltage lines with Up/Down; both of a pair move together at their distance
static void cursor_key(int key, unsigned rep, char *t, size_t n) {
    bool h = key == KEY_LEFT || key == KEY_RIGHT, time = cur.line < 3;
    if (h != time) {
        cat(t, n, sk_cursor_name(), time ? ": L/R" : ": Up/Dn", 0);
        return;
    }
    int which = cur.line % 3, d = (int)sk_step(rep);
    if (key == KEY_LEFT || key == KEY_DOWN) d = -d;
    int16_t *p = h ? cur.x : cur.y;
    int lo = h ? 0 : -UI_CURSOR_MAX, hi = h ? UI_CURSOR_COLS : UI_CURSOR_MAX;
    for (int i = 0; i < 2; i++) {
        if (which != 2 && which != i) continue;
        if (p[i] + d > hi) d = hi - p[i];
        if (p[i] + d < lo) d = lo - p[i];
    }
    for (int i = 0; i < 2; i++) {
        if (which == 2 || which == i) p[i] = (int16_t)(p[i] + d);
    }
    t[0] = 0;  // the readout box shows the result
}

SLOW static void announce(char *t, size_t n) {
    char ch[5] = {'C', 'H', (char)('0' + sel), ' ', 0};
    if (focus == SK_SCALE) cat(t, n, ch, "scale: Up/Dn V, L/R time", 0);
    else if (focus == SK_POS) cat(t, n, ch, "pos: Up/Dn V, L/R trig pt", 0);
    else if (focus == SK_TRIG) cat(t, n, "Trig: Up/Dn level, L/R trig pt", 0, 0);
    else cat(t, n, "Cursor ", sk_cursor_name(), cur.line < 3 ? ": L/R" : ": Up/Dn");
}

// F1-F3: the first tap selects the mode; the next one cycles the channel (Scale, Position) or the sweep (Trigger)
SLOW static void soft(enum sk_focus f, int key, char *t, size_t n) {
    undo.key = 0;
    if (focus != f) {
        focus = f;
        scale_seen = 0;
        announce(t, n);
    } else if (f == SK_TRIG) {
        struct scope_trigger tr;
        scope_trigger(&tr);
        undo.key = (uint8_t)key;
        undo.prev = (uint8_t)tr.sweep;
        enum scope_sweep next = (enum scope_sweep)((tr.sweep + 1) % 3);
        struct scope_info si;
        scope_info(&si);
        undo.run = si.running;
        scope_choose_sweep(next);  // F3's card shows the sweep; stopped, nothing else would tell it waits
        if (!si.running) cat(t, n, ui_sweep_names[next], " at Run", 0);
    } else if (ch2_on()) {
        undo.key = (uint8_t)key;
        undo.prev = sel;
        sel = (uint8_t)(3 - sel);
        announce(t, n);
    } else {
        cat(t, n, "CH2 is off", 0, 0);
    }
}

// F4 with the cursors on: the first tap gives them the arrows, the next ones step T1, T2, T1+2, V1, V2, V1+2
static void analyze(char *t, size_t n) {
    undo.key = KEY_F4;
    undo.focus = (uint8_t)focus;
    undo.line = cur.line;
    if (focus != SK_ANALYZE) {
        before = focus;
        focus = SK_ANALYZE;
        scale_seen = 0;
    } else {
        cur.line = (uint8_t)((cur.line + 1) % 6);
    }
    announce(t, n);
}

bool sk_key(int key, unsigned rep, uint32_t now, char *t, size_t n) {
    t[0] = 0;
    sync();
    switch (key) {
    case KEY_F1: soft(SK_SCALE, key, t, n); return true;
    case KEY_F2: soft(SK_POS, key, t, n); return true;
    case KEY_F3: soft(SK_TRIG, key, t, n); return true;
    case KEY_F4:
        if (!cur.on) return false;
        analyze(t, n);
        return true;
    case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT: break;
    default: return false;
    }
    undo.key = 0;
    bool vert = key == KEY_UP || key == KEY_DOWN;
    switch (focus) {
    case SK_SCALE:
        if (scale_due(key, rep, now)) scale_key(key, t, n);
        break;
    case SK_POS:
        if (vert) vpos_key(key, rep, t, n);
        else hpos_key(key, rep, t, n);
        break;
    case SK_TRIG:
        if (vert && seg_key(key, rep)) break;
        if (vert) level_key(key, rep, t, n);
        else hpos_key(key, rep, t, n);
        break;
    default: cursor_key(key, rep, t, n); break;
    }
    return true;
}

SLOW bool sk_back(char *t, size_t n) {
    if (!cur.on) return false;
    sk_cursors_set(false);
    cat(t, n, "Cursors off", 0, 0);
    return true;
}

// The middle of the extremes in uV (the range's V/div at the tip in mV): within half a count (V/div / 50) of 0 V it is 0 V
// exactly, else the level walks off the grid at 10 V/div (OpenOSC #55)
SLOW int64_t sk_midpoint_uv(double mid_uv, long tip_mv) {
    double half = (double)tip_mv * 1000 / 50 + 0.5;  // half a count, 0.5 uV for rounding
    if (mid_uv <= half && mid_uv >= -half) return 0;
    return (int64_t)(mid_uv < 0 ? mid_uv - 0.5 : mid_uv + 0.5);
}

// Level at the middle of the signal's extremes (AC: 0, the mean is removed before the comparator)
static bool level_midpoint(void) {
    struct scope_trigger tr;
    struct scope_meas m;
    double hi, lo;
    char f;
    scope_trigger(&tr);
    if (tr.gen) return false;
    if (tr.kind == SCOPE_TK_I2C && scope_i2c_both()) {  // both lines'
        bool one = scope_level_mid(1), two = scope_level_mid(2);
        return one || two;
    }
    if (tr.ac) {
        scope_set_trigger_mv(0);
        return true;
    }
    scope_measure(tr.source, &m);
    if (!m.on || !oscfmt_measure_value(OSCFMT_MAX, &m, &hi, &f) || !oscfmt_measure_value(OSCFMT_MIN, &m, &lo, &f)) return false;
    struct scope_channel c;
    scope_channel(tr.source, &c);
    scope_set_trigger_uv(sk_midpoint_uv((hi + lo) / 2 * 1e6, sk_range_tip_mv(&c)));
    return true;
}

SLOW void sk_level_50(char *t, size_t n) {
    scope_hoff_home();
    cat(t, n, level_midpoint() ? "Level 50%, trig point " : "No signal: trig point ", home_text(), 0);
}

SLOW void sk_home_view(char *t, size_t n) {
    scope_hoff_home();
    bool moved = scope_set_pos(1, 0) && scope_set_pos(2, 0);  // not stock's stopped record
    cat(t, n, moved ? "View centered" : "Trig point ", moved ? 0 : home_text(), 0);
}

SLOW bool sk_hold(int key, uint32_t now, char *t, size_t n) {
    (void)now;
    t[0] = 0;
    bool tapped = undo.key == key;
    undo.key = 0;
    switch (key) {
    case KEY_F1: {
        if (tapped) sel = undo.prev;  // the tap's channel change was not meant
        sync();
        struct scope_channel c;
        scope_channel(sel, &c);
        static const uint16_t factor[4] = {1, 10, 100, 1000};
        int next = (sk_probe_idx(&c) + 1) % 4;
        scope_set_probe(sel, factor[next]);
        char ch[16] = {'C', 'H', (char)('0' + sel), ' ', 'p', 'r', 'o', 'b', 'e', ' ', 0};
        cat(t, n, ch, ui_probe_names[next], 0);
        return true;
    }
    case KEY_F2:
        if (tapped) sel = undo.prev;
        sk_home_view(t, n);
        return true;
    case KEY_F3:
        if (tapped && undo.run) scope_set_sweep((enum scope_sweep)undo.prev);  // the tap's cycle was not meant
        else if (tapped) scope_choose_sweep((enum scope_sweep)undo.prev);
        sk_level_50(t, n);
        return true;
    case KEY_F4:
        if (!cur.on) return false;  // the tap opened the menu
        if (tapped) {
            focus = (enum sk_focus)undo.focus;
            scale_seen = 0;
            cur.line = undo.line;
        }
        return true;
    default: return false;
    }
}
