#include "autoset.h"

#include "hot.h"
#include "log.h"
#include "oscfmt.h"
#include "scope.h"
#include "scope_keys.h"
#include "ui/menu_scope.h"
#include "ui/widgets.h"
#include "vdiv.h"

#define MIN_PP_COUNTS 5     // less swing than this (0.2 div) is no signal: 1 V/div read 2-3 counts of noise on the scope
#define SETTLE_MIN_MS 300U  // after a change: at least this, or the window's time twice over, at most 2.5 s
#define SETTLE_MAX_MS 2500U
#define SETTLE_WINDOWS 2.2
// A search step waits this much more: max and min were still the old range's 300 ms after one at 1 ms/div (scope)
#define SEARCH_WAIT_MS 1500U
#define RELAY_MS 100U       // what a change across the attenuator costs inside scope_set_range_ch, before `now` moves
#define KEEP_SCORE 1.15     // the current timebase stays if it is within 15 % of the best one's fit

// Timebases to try, in this order, while no frequency can be measured: 1 ms, 100 us, 10 ms, 10 us, 100 ms, 1 us
static const uint8_t ladder[] = {16, 13, 19, 10, 22, 7};

// The first rounds look at the screen's period at 100 ns and 2 us/div, where a signal from 83 kHz to 55 MHz shows
// two periods at 250 MS/s: a counter at 1 ms/div (500 kS/s) takes 40 MHz for 416 Hz, and the aliased value looks fine
static const uint8_t survey[] = {4, 8};
#define SURVEY_N ((uint8_t)sizeof survey)
#define MIN_AUTO_TB 1  // 10 ns/div: at 5 ns the screen holds 2.4 periods of a 20 times interpolated trace
#define KNOWN_AGREE 0.25  // a later measurement within this of the surveyed frequency replaces it

// After the survey: the user's timebase, but at least 1 ms/div, whose 12 ms show an edge of anything from 42 Hz up
// (1 kHz was missed from 5 ns/div, an HDS242S, 2026-12-25)
#define BASE_TB 16
// No signal there either: look again at these V/div (50 mV, 10 mV) before giving up; 20 mVpp is half a count at 1 V/div
static const uint8_t search[] = {2, 0};

struct sig {
    bool on, valid, clipped, has_hz;
    double pp, hi, lo, hz, scr_hz;
    int probe;
};

static struct {
    bool active;
    uint8_t round, ladder, survey, search, seen;  // seen: bit per channel that has shown a signal
    uint8_t source;                               // the trigger source when it started: kept while it has a signal
    double known_hz;  // from the survey, 0 until seen
    uint32_t round_start, ready_at, start, extra;  // extra: blocking time of this round's changes, not in `now`
    int progress;
    struct {
        uint16_t tb;
        uint32_t uv[2];  // V/div
        enum scope_sweep sweep;
        bool running;
        enum scope_edge edge;
        uint8_t kind;  // enum scope_trig_kind
        int64_t level;
        bool segs;     // off meanwhile: they wait for triggers
    } was;
} st;

static double dabs(double v) { return v < 0 ? -v : v; }

int autoset_pick_range(double hi_v, double lo_v, double pos_div, int probe) {
    double up = AUTOSET_EXTREME_DIV - pos_div, down = AUTOSET_EXTREME_DIV + pos_div;  // room above and below
    if (up < 1) up = 1;  // a trace moved to the edge: at least a division, not the largest range
    if (down < 1) down = 1;
    double need = (hi_v - lo_v) / AUTOSET_FILL_DIV, top_v = hi_v > 0 ? hi_v / up : 0, bot_v = lo_v < 0 ? -lo_v / down : 0;
    double ext = top_v > bot_v ? top_v : bot_v;
    if (ext > need) need = ext;
    int top = 0;
    for (int r = 0; r < (int)scope_range_count(); r++) {
        if (!scope_range_settable(r)) continue;
        top = r;
        if (scope_range_mv(r) * (double)probe / 1000.0 >= need) return r;
    }
    return top;
}

static double fit(unsigned i, double ideal_s) {  // 1 for a perfect timebase, larger the further off (a ratio)
    double r = (double)scope_timebase_ns(i) * 1e-9 / ideal_s;
    return r > 1 ? r : 1 / r;
}

unsigned autoset_pick_timebase(double hz, unsigned cur) {
    double ideal = AUTOSET_PERIODS / (12.0 * hz);
    unsigned best = MIN_AUTO_TB;
    for (unsigned i = MIN_AUTO_TB + 1; i < scope_timebase_count(); i++) {
        if (fit(i, ideal) < fit(best, ideal)) best = i;
    }
    return cur < scope_timebase_count() && fit(cur, ideal) <= fit(best, ideal) * KEEP_SCORE ? cur : best;
}

static uint32_t settle_ms(void) {
    double ms = 12.0 * (double)scope_timebase_ns(scope_timebase_applied()) * 1e-6 * SETTLE_WINDOWS;
    double fresh = scope_fresh_ms() + 50.0;  // our gateware at 10-50 ms/div: later than the windows
    if (ms < fresh) ms = fresh;
    return ms < SETTLE_MIN_MS ? SETTLE_MIN_MS : ms > SETTLE_MAX_MS ? SETTLE_MAX_MS : (uint32_t)ms;
}

static void read_sig(int ch, struct sig *s) {
    struct scope_meas m;
    struct scope_channel c;
    double hi, lo, hz;
    char f1, f2, f3;
    scope_measure(ch, &m);
    scope_channel(ch, &c);
    *s = (struct sig){.on = m.on, .probe = c.probe};
    if (!m.on || !oscfmt_measure_value(OSCFMT_MAX, &m, &hi, &f1) || !oscfmt_measure_value(OSCFMT_MIN, &m, &lo, &f2)) return;
    s->hi = hi;
    s->lo = lo;
    s->pp = hi - lo;
    s->clipped = f1 || f2;
    s->valid = m.swing >= MIN_PP_COUNTS;
    log_printf("auto setup: CH%d raw max %d min %d, V/div %lu mV, %s", ch, m.max, m.min, (unsigned long)m.mv,
               s->valid ? "signal" : "none");
    s->has_hz = s->valid && oscfmt_measure_value(OSCFMT_FREQ, &m, &hz, &f3);
    if (s->has_hz) s->hz = hz;
    if (s->valid) s->scr_hz = m.scr_hz;
}

static void vdiv_to(int ch, uint32_t uv) {  // a V/div change, counting the relay's wait
    struct scope_channel c;
    scope_channel(ch, &c);
    if ((c.range >= 5) != (vdiv_range(uv) >= 5)) st.extra += RELAY_MS;
    scope_set_vdiv_uv(ch, uv);
}

unsigned autoset_base_timebase(unsigned was) {  // by time: a fine timebase's number is past every step's
    return scope_timebase_ns(was) > scope_timebase_ns(BASE_TB) ? was : BASE_TB;
}
static unsigned base_tb(void) { return autoset_base_timebase(st.was.tb); }

// True when it moved a channel to look again
static bool search_down(uint32_t now) {
    while (st.search < sizeof search && now - st.start < AUTOSET_TIMEOUT_MS) {
        bool moved = false;
        for (int ch = 1; ch <= 2; ch++) {
            struct scope_channel c;
            scope_channel(ch, &c);
            if (c.on && c.range > search[st.search]) {
                vdiv_to(ch, vdiv_step_uv(search[st.search]));
                moved = true;
            }
        }
        st.search++;
        if (moved) {
            scope_set_timebase(base_tb());
            st.extra += SEARCH_WAIT_MS;
            return true;
        }
    }
    return false;
}

static void restore(void) {
    if (st.was.kind != SCOPE_TK_EDGE || st.was.edge == SCOPE_EDGE_EITHER) {  // what Auto Setup replaced
        scope_set_trig_kind((enum scope_trig_kind)st.was.kind);
        if (st.was.edge != SCOPE_EDGE_RISE) scope_set_edge(st.was.edge);
    }
    struct scope_info si;
    scope_info(&si);
    if (si.timebase != st.was.tb) scope_set_timebase(st.was.tb);
    for (int ch = 1; ch <= 2; ch++) {
        struct scope_channel c;
        scope_channel(ch, &c);
        if (c.on && c.uv != st.was.uv[ch - 1]) scope_set_vdiv_uv(ch, st.was.uv[ch - 1]);
    }
    if (scope_kind_bus(st.was.kind)) scope_set_trigger_uv(st.was.level);  // UART, I2C: the middle of a line, not of this signal
    if (st.was.segs) scope_set_segments(true);
    scope_set_sweep(st.was.sweep);
    if (!st.was.running) scope_stop_now();  // stopped (or stopping) before: at once, no fresh record awaited
}

void autoset_start(uint32_t now) {
    struct scope_info si;
    struct scope_trigger t;
    scope_info(&si);
    scope_trigger(&t);
    st.was.segs = scope_segments_on();
    scope_set_segments(false);
    st.was.tb = si.timebase;
    st.was.running = si.running && !si.stopping;
    st.was.sweep = t.sweep;
    st.was.kind = (uint8_t)t.kind;
    st.was.edge = t.edge;
    st.was.level = t.level_uv;
    st.source = (uint8_t)t.source;
    // As OpenOSC's auto_setup.cpp: Edge, rising for a qualified kind, kept at the end; for Either too, which would draw
    // the signal both ways round
    if (t.kind != SCOPE_TK_EDGE || t.edge == SCOPE_EDGE_EITHER) {
        scope_set_trig_kind(SCOPE_TK_EDGE);
        if (t.edge != SCOPE_EDGE_RISE) scope_set_edge(SCOPE_EDGE_RISE);
    }
    for (int ch = 1; ch <= 2; ch++) {
        struct scope_channel c;
        scope_channel(ch, &c);
        st.was.uv[ch - 1] = c.uv;
    }
    scope_set_sweep(SCOPE_SWEEP_AUTO);  // also runs: a Normal or Single sweep without a trigger measures nothing
    scope_set_timebase(survey[0]);
    st.active = true;
    st.round = st.ladder = st.survey = st.search = st.seen = 0;
    st.known_hz = 0;
    st.start = st.round_start = now;
    st.ready_at = now + settle_ms();
    st.progress = 0;
    log_printf("auto setup: start, timebase %u", st.was.tb);
}

void autoset_cancel(void) {
    if (!st.active) return;
    st.active = false;
    restore();
    log_printf("auto setup: cancelled");
}

FAST bool autoset_active(void) { return st.active; }
int autoset_progress(void) { return st.progress; }

static void cat(char *t, size_t n, const char *a, const char *b, const char *c) {
    size_t o = 0;
    const char *p[3] = {a, b, c};
    for (int i = 0; i < 3; i++) {
        for (const char *s = p[i]; s && *s && o + 1 < n; s++) t[o++] = *s;
    }
    t[o] = 0;
}

// The trigger source stays on the user's channel while it has a signal, else the larger one; its middle is the level (AC: 0)
static void finish(const struct sig sg[2], int lead, char *toast, size_t n) {
    struct scope_trigger tr;
    struct scope_channel c;
    scope_trigger(&tr);
    scope_set_source(lead);
    double mid = tr.coupling != SCOPE_TC_DC ? 0 : (sg[lead - 1].hi + sg[lead - 1].lo) / 2 * 1e6;
    scope_set_trigger_uv((int64_t)(mid < 0 ? mid - 0.5 : mid + 0.5));
    scope_hoff_home();
    if (st.was.segs) scope_set_segments(true);
    st.active = false;
    scope_channel(lead, &c);
    struct scope_info si;
    scope_info(&si);
    char ch[5] = {'C', 'H', (char)('0' + lead), ' ', 0}, f[16] = "";
    char head[24];
    cat(head, sizeof head, "Auto ", ch, sk_vdiv_name(&c));
    if (sg[lead - 1].has_hz) {
        f[0] = ' ';
        ui_fmt_si_short(f + 1, sg[lead - 1].hz, "Hz");
    }
    char mid2[12];
    cat(mid2, sizeof mid2, " ", sk_timebase_name(si.timebase), 0);
    char tail[28];
    cat(tail, sizeof tail, mid2, f, 0);
    cat(toast, n, head, tail, 0);
    log_printf("auto setup: done after %u rounds, CH%d, timebase %u", st.round + 1U, lead, si.timebase);
}

static int step_ranges(const struct sig sg[2]) {  // returns the number of V/div changes
    int changed = 0;
    for (int ch = 1; ch <= 2; ch++) {
        const struct sig *s = &sg[ch - 1];
        struct scope_channel c;
        scope_channel(ch, &c);
        if (s->valid) st.seen |= (uint8_t)(1U << (ch - 1));
        if (s->on && !s->valid && !(st.seen >> (ch - 1) & 1U) && c.uv != st.was.uv[ch - 1]) {
            vdiv_to(ch, st.was.uv[ch - 1]);  // the search lowered it and found nothing here: back to what it was
            changed++;
        }
        if (!s->on || !s->valid) continue;
        int want = autoset_pick_range(s->hi, s->lo, c.pos / 25.0, s->probe);
        if (s->clipped && want <= c.range) want = c.range + 1;  // the extremes are only lower bounds
        if (want > c.range && !scope_range_settable(want)) continue;
        if (scope_range_settable(want) && vdiv_step_uv((unsigned)want) != c.uv) {  // a fine V/div gives way to a step
            vdiv_to(ch, vdiv_step_uv((unsigned)want));
            changed++;
        }
    }
    return changed;
}

static void survey_next(void) {
    st.survey++;
    scope_set_timebase(st.survey < SURVEY_N ? survey[st.survey] : base_tb());
}

// The survey's look at the screen: the first period seen fixes the frequency; else the next survey timebase, and
// after the last one base_tb(). True when it changed the timebase.
static bool step_survey(const struct sig *lead) {
    if (lead->scr_hz > 0) {
        st.known_hz = lead->scr_hz;
        st.survey = SURVEY_N;
        return false;
    }
    survey_next();
    return true;
}

static bool ladder_next(unsigned cur) {
    while (st.ladder < sizeof ladder) {
        unsigned tb = ladder[st.ladder++];
        if (tb != cur) {
            scope_set_timebase(tb);
            return true;
        }
    }
    return false;
}

// Timebase: from the lead channel's frequency; none measurable: the next one of the ladder, in the LAST round the user's
static bool step_timebase(const struct sig *lead, bool last) {
    struct scope_info si;
    scope_info(&si);
    if (lead->has_hz) {
        unsigned want = autoset_pick_timebase(lead->hz, si.timebase);
        if (want != si.timebase) {
            scope_set_timebase(want);
            return true;
        }
        return false;
    }
    if (!last && ladder_next(si.timebase)) return true;
    if (si.timebase != st.was.tb) {  // nothing found: back to where it was
        scope_set_timebase(st.was.tb);
        return true;
    }
    return false;
}

// No channel shows a signal: the rest of the survey at the user's V/div, then lower V/div; where one was seen before,
// this timebase is the reason, so the next one. False: nothing left to try
static bool look_on(uint32_t now) {
    if (st.survey < SURVEY_N) {
        survey_next();
        if (st.survey == SURVEY_N) st.extra += SEARCH_WAIT_MS;
        return true;
    }
    if (!st.seen) return search_down(now);
    struct scope_info si;
    scope_info(&si);
    return st.round + 1U < AUTOSET_ROUNDS && now - st.start < AUTOSET_TIMEOUT_MS && ladder_next(si.timebase);
}

bool autoset_poll(uint32_t now, char *toast, size_t n) {
    toast[0] = 0;
    if (!st.active) return false;
    if ((int32_t)(now - st.ready_at) < 0) {
        uint32_t span = st.ready_at - st.round_start;
        int frac = span ? (int)((now - st.round_start) * 1000U / span) : 1000;
        int p = ((int)st.round * 1000 + frac) / 5;  // three rounds are the usual, five without a signal
        st.progress = p > 950 ? 950 : p;
        return false;
    }
    struct sig sg[2];
    read_sig(1, &sg[0]);
    read_sig(2, &sg[1]);
    int lead = 0;
    for (int i = 0; i < 2; i++) {
        if (sg[i].valid && (!lead || sg[i].pp > sg[lead - 1].pp)) lead = i + 1;
    }
    if (st.source >= 1 && st.source <= 2 && sg[st.source - 1].valid) lead = st.source;  // the user's choice stays (OpenOSC #22)
    st.extra = 0;
    if (!lead && look_on(now)) {
        st.round++;
        st.round_start = now;
        st.ready_at = now + settle_ms() + st.extra;
        return false;
    }
    if (!lead) {
        st.active = false;
        restore();
        // An old level could miss the next signal (owner, 2026-12-02); an idle bus shows none, and 0 V would miss it
        if (!scope_kind_bus(st.was.kind)) scope_set_trigger_uv(0);
        cat(toast, n, "Auto Setup: no signal", 0, 0);
        log_printf("auto setup: no signal");
        return true;
    }
    bool last = st.round + 1U >= AUTOSET_ROUNDS || now - st.start >= AUTOSET_TIMEOUT_MS;
    bool changed = step_ranges(sg) > 0;
    struct sig *ls = &sg[lead - 1];
    if (st.survey < SURVEY_N && step_survey(ls)) {
        changed = true;  // another timebase: look again before deciding anything
    } else {
        if (st.known_hz > 0) {  // the surveyed frequency, unless a later reading refines it
            bool near = ls->has_hz && dabs(ls->hz / st.known_hz - 1) <= KNOWN_AGREE;
            ls->hz = near ? ls->hz : st.known_hz;
            ls->has_hz = true;
        }
        changed |= step_timebase(ls, last);
    }
    if (changed && !last) {
        st.round++;
        st.round_start = now;
        st.ready_at = now + settle_ms() + st.extra;
        return false;
    }
    finish(sg, lead, toast, n);
    return true;
}
