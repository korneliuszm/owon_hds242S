// Captures that follow by themselves (ACQ_MODE's REPEAT, TRACE_CTRL's LIVE), scope.c and scope_hw_fh.c on our gateware's
// Verilated core: a spike in one capture of many reaches the panel, and doesn't with an image that can't (FEATURES
// bit 2 clear); every record drawn at its own trigger; a Stop at any moment leaves one whole record and its trigger;
// the captures a second at each timebase. Built twice: on the design as built (the rate, the stops, spikes against the
// real frame) and on the quick model (gw_model.h) for what waits for frames; the milliseconds below are the MCU's.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deepread.h"
#include "gw_memo.h"
#include "gw_model.h"
#include "test_rand.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_priv.h"

uint8_t rec_image[0x674];  // zeroed: scope.c's fallbacks
static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static bool older;  // FEATURES reads without REPEAT

uint16_t fpga_read(uint8_t index) { return index == 0x0F && older ? gw_read(index) & 3U : gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) {
    if (older && (index == 0x11 || index == 0xD0)) CHECK(!(value & 0x80));
    if (older) CHECK(index != 0xDC);
    gw_write(index, value);
}
static uint32_t ms_ahead;  // the MCU's clock past the model's
uint32_t board_millis(void) { return gw_millis() + ms_ahead; }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("  log: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

// ---- the ADC: a sine a channel, and a spike on CH1 for a few clocks ----

static struct sig {
    double period, amp, phase;  // clocks; counts
} sig[2];
static uint64_t spike_at;    // clocks; spike_len long
static unsigned spike_len = 4;  // clocks: 32 ns
static unsigned spike_more;  // as many again after it, SPIKE_GAP apart
static int half_b;         // interleaved, half B's zero, as the trims expect it

#define SPIKE 110
#define SPIKE_GAP 5625U  // 45 us

static double wave(int k, double t) { return sig[k].amp * sin(2 * M_PI * (fmod(t, sig[k].period) + sig[k].phase) / sig[k].period); }
static int8_t sample_at(int k, double t) { return (int8_t)lround(wave(k, t)); }
static int8_t sample(int k, double t) {
    static struct gw_memo memo[2];
    return gw_memo_at(&memo[k], sig[k].period, sig[k].amp, sig[k].phase, 0, sample_at, k, t);
}

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    double t = (double)clock;
    uint64_t since = clock - spike_at;
    bool spike = since <= (uint64_t)spike_more * SPIKE_GAP + spike_len && since % SPIKE_GAP < spike_len;
    s->a_rise = s->a_fall = (uint8_t)(spike ? SPIKE : sample(0, t));
    s->b_rise = s->b_fall = (uint8_t)(sc.ch2.on ? sample(1, t) : spike ? SPIKE : sample(0, t + 0.5) + half_b);
}

static void boot(void) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}  // fpga_wait_ready
    sc.ch1.range = 6, sc.ch1.uv = 1000000;
    sc.ch2.range = 3, sc.ch2.uv = 100000;
    scope_init();
    CHECK(scope_hw == &scope_hw_fh);
    scope_set_range_ch(1, 4);
    scope_set_range_ch(2, 4);
    scope_settled();
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    fpga_write(0x02, 1);  // the MCU's layer clear: the traces below show
    for (unsigned k = 0; k < 19200; k++) fpga_write(0x01, 0);
    fpga_write(0x02, 0);
    fpga_write(0xC2, 0xF800);  // CH1
    fpga_write(0xC3, 0x07E0);  // CH2
    fpga_write(0xC7, 0x001F);
    fpga_write(0xCD, 0x0841);
    sig[0] = (struct sig){.period = 277, .amp = 50, .phase = 13};
    sig[1] = (struct sig){.period = 191, .amp = 30};
    gw_adc_source(adc, NULL);
    scope_set_trigger_uv(81000);  // 10 counts at 200 mV/div
    scope_set_display(2, false);
}

static void poll_us(uint32_t us) {
    uint64_t end = gw_time_ns() + (uint64_t)us * 1000U;
    while (gw_time_ns() < end) scope_poll();
}

static void poll_ms(uint32_t ms) { poll_us(ms * (gw_ms_ns() / 1000U)); }

static bool quick(void) { return gw_ms_ns() != 1000000U; }

static void poll_frames(uint32_t n) {
    uint32_t f = gw_panel_frames();
    while (gw_panel_frames() < f + n) scope_poll();
}

static void timer_passes(uint32_t ms) {  // a wait that is only the firmware's: its clock on, then two frames with that
    ms_ahead += ms;
    poll_frames(2);
}

static bool is_live(void) { return (fpga_read(0x11) & 0x80) && (fpga_read(0xD0) & 0x80); }

static int8_t rec1[DEEP_LEN];

// ---- a spike in one capture of many ----

static bool above(uint16_t colour) {  // well above the sine, whose top is at row 69
    const uint16_t *px = gw_panel_frame();
    for (int y = 21; y < 50; y++)
        for (int x = 12; x < 311; x++)
            if (px[y * 320 + x] == colour) return true;
    return false;
}
static bool bright_spike(void) { return above(0xF800); }  // CH1's colour: the last capture's
static bool dim_spike(void) { return above(0x7800); }     // half of it: the frame's other captures, and persistence
static bool spike_shown(void) { return bright_spike() || dim_spike(); }

static unsigned bright_columns(void) {
    const uint16_t *px = gw_panel_frame();
    unsigned n = 0;
    for (int x = 12; x < 311; x++) {
        int y = 21;
        while (y < 219 && px[y * 320 + x] != 0xF800) y++;
        n += y < 219;
    }
    return n;
}

// Bursts 4 frames apart, each of 4 spikes of 32 ns over 135 us: how many show, and the most frames one is in. The
// screen is 60 of a record's 131 us with the whole memory, so a burst always has a spike in some record's view
static unsigned burst_dim;  // of bursts' frames with a spike, those with it dim alone, in columns all bright below
static void bursts(unsigned n, unsigned *seen, unsigned *frames, unsigned *captures, unsigned *read,
                   unsigned *others) {
    *seen = *frames = *read = *others = burst_dim = 0;
    spike_more = 3;
    uint16_t c0 = fpga_read(0x19);
    for (unsigned k = 0; k < n; k++) {
        spike_at = gw_clocks() + 1000U + test_rand() % (12U * (gw_ms_ns() / 8U));
        unsigned shown = 0;
        int top = 0, poll_top = 0, swing = 0;
        for (unsigned f = 0; f < 4; f++) {
            for (uint32_t end = gw_panel_frames() + 1U; gw_panel_frames() < end;) {
                poll_ms(3);  // a picture's readings stay a frame, 15 ms
                struct scope_meas m;
                struct scope_info si;
                scope_measure(1, &m);
                scope_info(&si);
                top = m.max > top ? m.max : top;
                poll_top = si.max > poll_top ? si.max : poll_top;
                swing = m.max > 70 && m.swing > swing ? m.swing : swing;
            }
            shown += spike_shown();
            burst_dim += dim_spike() && !bright_spike() && bright_columns() > 290;
        }
        *seen += shown > 0;
        *read += top > 70 && poll_top > 70;  // the sine's top is 48
        *others += top > 70 && swing < 110;    // and not in the frame's last capture
        if (shown > *frames) *frames = shown;
    }
    spike_more = 0;
    *captures = (uint16_t)(fpga_read(0x19) - c0);
}

static void glitch(void) {
    boot();
    scope_set_timebase(9);  // 5 us/div, the whole memory
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    poll_ms(40);
    CHECK(is_live() && !spike_shown());
    unsigned seen, frames, n, read, others, all = quick() ? 6 : 2;  // 78 captures a burst in the quick model, or 320
    bursts(all, &seen, &frames, &n, &read, &others);
    printf("bursts of 32 ns spikes among %u captures: %u of %u on the panel, for %u frames at most, dim in %u; in the "
           "maximum %u, %u of them not from the last capture\n", n, seen, all, frames, burst_dim, read, others);
    CHECK(burst_dim >= all / 2 + all / 4);
    CHECK(read == all && others >= all / 2 + all / 4);
    CHECK(n > all * (quick() ? 90U : 312U) && seen == all && frames <= 2);  // 2: over a frame's start
}

// The pictures since a burst: MEAS_SEQ moves as one changes, FMAX says whether it has the spike. That is up to two passes
// after the panel's frame has begun, so the panel's frames don't tell which picture a capture is in
struct pictures { uint16_t seq, rec; uint64_t at; unsigned n, in_view; bool has, had; };
static void look(struct pictures *p) {
    uint16_t rec = fpga_read(0x19), seq = fpga_read(0x91);
    uint64_t now = gw_clocks();
    if (rec != p->rec) {  // whole since the last look: 8192 clocks from its trigger on, its view 3750 about that
        for (unsigned k = 0; k <= spike_more; k++) {
            uint64_t t = spike_at + k * SPIKE_GAP + 8192U;
            p->in_view += t + 3750U > now + 100U && t + 100U < p->at + 3750U;
        }
        p->rec = rec;
    }
    p->at = now;
    if (seq == p->seq) return;
    p->n += (uint16_t)(seq - p->seq);
    p->seq = seq;
    struct scope_meas m;
    scope_measure(1, &m);
    p->has = m.max > 70;
    p->had = p->had || p->has;
}

// Four spikes, two captures and more after the last (the last whole record has none), then a Stop. True if the picture
// hadn't changed since, so that the one kept has them
static bool stop_after_burst(struct pictures *p) {
    spike_at = gw_clocks() + 1000U;
    spike_more = 3;
    *p = (struct pictures){.seq = fpga_read(0x91), .rec = fpga_read(0x19), .at = gw_clocks()};
    for (uint64_t end = gw_clocks() + 56250U; gw_clocks() < end;) scope_poll(), look(p);
    scope_run(false);
    look(p);
    return p->n == 0;
}

static void look_frames(struct pictures *p, uint32_t n) {
    for (uint32_t f = gw_panel_frames(); gw_panel_frames() < f + n;) scope_poll(), look(p);
}

// A Stop keeps the frame's picture, spikes of captures before the last one too, and its readings, through a read of the
// record and a redraw of the same view; a move or another V/div then draws the last record alone
static void kept(void) {
    boot();
    scope_set_timebase(9);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    unsigned shown = 0, still = 0, gone = 0, lost = 0;
    for (unsigned k = 0; k < 8; k++) {
        sig[0].amp = k % 4 == 3 ? 20 : 50;
        scope_run(true);
        poll_us((20000 + test_rand() % 15000U) * (gw_ms_ns() / 1000U) / 1000U);  // 20 to 35 ms
        if (k % 2) {  // or about a picture's change, as kept_edges
            poll_frames(1);
            gw_run_clocks(1881000U * (gw_ms_ns() / 1000U) / 1000U - 75000U + test_rand() % 100000U);
        }
        CHECK(is_live());
        struct pictures p;
        bool same = stop_after_burst(&p);
        int8_t pts[SCOPE_SCREEN_POINTS];
        if (k % 2) CHECK(scope_read_screen(1, pts, SCOPE_SCREEN_POINTS) == (int)SCOPE_SCREEN_POINTS);  // before its frame
        look_frames(&p, 3);
        struct scope_meas m;
        scope_measure(1, &m);
        bool seen = spike_shown();
        shown += seen && m.max > 70 && m.swing < 110;
        lost += same && !seen;
        CHECK(deep_read(1, rec1, DEEP_LEN) == (int)DEEP_LEN);  // reads, then redraws
        int top = -128;
        for (unsigned i = 0; i < DEEP_LEN; i++) top = rec1[i] > top ? rec1[i] : top;
        CHECK(top < 60);  // the record has none
        scope_deep_restore();
        poll_frames(2);
        scope_measure(1, &m);
        if (!seen || !spike_shown() || m.max <= 70)
            printf("stop %u: seen %d, later %d, maximum %d, swing %u, TRACE_CTRL %04X\n", k, seen, spike_shown(), m.max,
                   m.swing, fpga_read(0xD0));
        still += spike_shown() == seen && (m.max > 70) == seen && (fpga_read(0xD0) & 0xC0) == 0xC0;
        if (k % 4 == 3) CHECK(scope_set_range_ch(1, 3));  // 100 mV/div: the attenuator stays
        else if (k % 4 == 1) scope_set_display(2, true);
        else if (k == 4) CHECK(scope_set_timebase(8));  // zoomed in: 2 us/div
        else if (k == 6) CHECK(scope_set_pos(1, -10));
        else CHECK(scope_set_hoff(k % 4 ? -7 : 5));
        poll_frames(2);
        scope_measure(1, &m);
        bool left = spike_shown() || m.max >= 70 || (fpga_read(0xD0) & 0xC0) != 0x40;
        if (left) printf("stop %u, moved: seen %d, maximum %d, TRACE_CTRL %04X\n", k, spike_shown(), m.max, fpga_read(0xD0));
        gone += !left;
        scope_set_range_ch(1, 4);
        scope_set_display(2, false);
        scope_set_timebase(9);
        scope_set_pos(1, 0);
        scope_set_hoff(0);
    }
    spike_more = 0;
    printf("8 stops after a burst: the spike stays on %u (lost on %u with no new picture between), after a read and a redraw "
           "on %u, gone after a move on %u\n", shown, lost, still, gone);
    CHECK(shown >= 4 && !lost && still == 8 && gone == 8);
}

// The burst and the Stop anywhere about a picture's change: it is in the picture kept if none came between, and never in
// none at all: no capture waits for a picture's last pass
static void kept_edges(void) {
    boot();
    scope_set_timebase(9);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    unsigned same = 0, kept_on = 0, unseen = 0;
    for (unsigned k = 0; k < 12; k++) {
        scope_run(true);
        poll_frames(3);
        // From 0.6 ms before a frame's start to 0.2 after it, the Stop 0.45 ms later
        poll_frames(1);
        gw_run_clocks(1881000U * (gw_ms_ns() / 1000U) / 1000U - 75000U + test_rand() % 100000U);
        struct pictures p;
        bool whole = stop_after_burst(&p);
        look_frames(&p, 3);
        CHECK(spike_shown() == p.has);
        same += whole;
        kept_on += whole && p.has;
        unseen += !p.had;
        if (!p.had || (whole && !p.has)) printf("stop %u: %u pictures after, the burst in one %d, in %u views\n", k, p.n, p.had, p.in_view);
    }
    spike_more = 0;
    printf("12 stops near a picture's change: none changed since the burst on %u, kept on %u of them; in no picture on %u\n",
           same, kept_on, unseen);
    CHECK(same >= 1 && kept_on == same && !unseen);
}

// ---- persistence ----

static void leave_spike(void) {  // until the band has one, its picture long gone
    for (unsigned k = 0; k < 16; k++) {  // with a holdoff the captures' views see a fifth of the time
        spike_at = gw_clocks() + 1000U;
        spike_more = 3;
        poll_frames(4);
        if (dim_spike()) break;
    }
    spike_more = 0;
    CHECK(dim_spike() && !bright_spike());
}

// Off by default
static void persist_on(void) {
    boot();
    sig[0].amp = 20;
    scope_set_timebase(9);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    poll_frames(3);
    CHECK(fpga_read(0xDC) == 0 && scope_can_persist() && !scope_persist() && scope_can_clear());
    CHECK(scope_set_persist(true));
    timer_passes(230);  // past the second clear
}

// Every change that moves the trace, and Clear display, start again without the spike. Each comes before the last one's
// second clear (PERSIST_SETTLE_MS)
static void change(unsigned k) {
    switch (k) {
    case 0: CHECK(scope_clear_display()); break;
    case 1: CHECK(scope_set_pos(1, 8)); break;
    case 2: scope_set_trigger_uv(20000); break;
    case 3: scope_set_edge(SCOPE_EDGE_FALL); break;
    case 4: CHECK(scope_set_hoff(6)); break;
    case 5: CHECK(scope_set_range_ch(1, 3)); break;
    case 6: CHECK(scope_set_timebase(8)); break;
    case 7: CHECK(scope_set_display(2, true)); break;
    case 8: CHECK(scope_set_pos(2, -20)); break;
    case 9: CHECK(scope_set_source(2)); break;
    case 10: scope_set_input(1, SCOPE_IN_AC); break;
    case 11: CHECK(scope_set_acq(SCOPE_ACQ_PEAK)); break;
    case 12: CHECK(scope_set_noise_reject(true)); break;
    case 13: CHECK(scope_set_edge(SCOPE_EDGE_EITHER)); break;
    case 14: CHECK(scope_set_coupling(SCOPE_TC_LFREJ)); break;
    case 15: scope_set_holdoff(100000); break;
    default: CHECK(scope_set_vdiv_uv(1, 90000) && fpga_read(0xD4) == 0x11C); break;  // of the 100 mV range: its gain alone
    }
}

static void persist_changes(unsigned from, unsigned to) {
    persist_on();
    sig[0].amp = 40;  // past the hysteresis on both edges at every level below
    for (unsigned k = 0; k < from; k++) change(k);  // the later ones start from what these leave
    if (from) timer_passes(230);
    for (unsigned k = from; k < to; k++) {
        if (k == 9) {  // both levels the same: the source alone changes, not the level with it
            CHECK(scope_set_source(2));
            scope_set_trigger_uv(40000);  // whole counts at both V/div
            CHECK(scope_set_source(1));
            scope_set_trigger_uv(40000);
            CHECK(sc.ch1.trig_uv == sc.ch2.trig_uv);
        }
        leave_spike();
        change(k);
        for (unsigned f = 0; f < 3 && fpga_read(0xDC) != 1; f++) poll_frames(1);
        poll_frames(1);  // a whole one since
        bool left = dim_spike();
        uint16_t reg = fpga_read(0xDC);  // 3: the clear still waits for a picture of the new setup
        CHECK(!left && reg == 1);
        if (left || reg != 1) printf("change %u: spike %d, TRACE_PERSIST %u, ACQ_STATUS %04X, records %u\n", k, left, reg,
                                     fpga_read(0x1A), fpga_read(0x19));
    }
    timer_passes(210);
    CHECK(fpga_read(0xDC) == 1);
}

static void persist_moves(void) { persist_changes(0, 8); }
static void persist_settings(void) { persist_changes(8, 17); }

static void poll_records(unsigned n);
static void leave_slow_spike(void) {  // at 2 ms/div: a capture takes 8 to 15 of the quick model's frames
    for (unsigned k = 0; k < 4 && !dim_spike(); k++) {
        spike_at = gw_clocks() + 1000U;
        poll_records(2);
        poll_frames(2);
    }
    CHECK(dim_spike() && !bright_spike());
}

// A spike stays after its picture has gone, through reads, a Stop and Run; off under roll
static void persist(void) {
    persist_on();
    leave_spike();
    CHECK(scope_pause(true) && deep_read(1, rec1, DEEP_LEN) == (int)DEEP_LEN && scope_pause(false));
    poll_frames(3);
    CHECK(dim_spike() && is_live());  // a host's read moves nothing
    scope_run(false);
    poll_frames(3);
    CHECK(dim_spike() && fpga_read(0xDC) == 1);
    scope_run(true);
    poll_frames(3);
    CHECK(dim_spike());
    // Stopped: a move or a zoom draws the last record alone, and the band starts from it
    for (unsigned k = 0; k < 3; k++) {
        scope_run(true);
        poll_frames(2);
        leave_spike();
        scope_run(false);
        poll_frames(2);
        CHECK(dim_spike() && (k == 0 ? scope_set_hoff(6) : k == 1 ? scope_set_pos(1, -8) : scope_set_timebase(8)));
        poll_frames(3);
        CHECK(!dim_spike() && fpga_read(0xDC) == 1);
        scope_set_hoff(0);
        scope_set_pos(1, 0);
    }
    scope_set_timebase(9);
    // Off while rolling, by itself; on again after
    scope_run(true);
    poll_frames(3);  // the timebase's clear is done: until then bit 1 stays, rolling too
    CHECK(scope_set_roll(SCOPE_ROLL_ON) && scope_set_timebase(20));  // 20 ms/div
    poll_frames(2);
    CHECK(fpga_read(0xDC) == 0 && scope_persist());
    scope_set_roll(SCOPE_ROLL_AUTO);
    scope_set_timebase(9);
    poll_frames(2);
    CHECK(fpga_read(0xDC) & 1);
    CHECK(scope_set_persist(false));
    CHECK(!(fpga_read(0xDC) & 1));
}

static void older_glitch(void) {  // the same on an image that can't: the MCU starts each capture, one drawn a frame
    older = true;
    boot();
    CHECK(!scope_can_persist() && !scope_set_persist(true) && !scope_persist() && scope_clear_display());
    scope_set_timebase(9);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    poll_ms(40);
    unsigned seen, frames, n, read, others;
    bursts(8, &seen, &frames, &n, &read, &others);  // one record a frame: 195 us of its 4.3 ms would do, 1 in 22
    printf("an older image: %u captures, %u of 8 bursts on the panel\n", n, seen);
    CHECK(n >= 20 && n <= 40 && seen <= 2 && read <= 2 && others == 0);
    older = false;
}

// ---- each record at its own trigger ----

// CH1's rows on the panel against the stream about the trigger: the sine crosses the level at x 160 in every record
static void place(void) {
    boot();
    static const struct {
        unsigned tb;
        bool two;
        bool falling;
        double period;
    } cases[] = {{0, false, false, 36.7}, {0, true, true, 41.3}, {3, false, true, 61.7}, {3, true, false, 61.7},
                 {7, false, false, 613.3}, {9, true, false, 1277.9}, {11, false, true, 7331.3}};
    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        sig[0].period = cases[k].period;
        sig[0].amp = 80;
        scope_set_display(2, cases[k].two);
        scope_set_edge(cases[k].falling);
        scope_set_timebase(cases[k].tb);
        scope_set_sweep(SCOPE_SWEEP_NORMAL);
        half_b = -(int8_t)(fpga_read(0x66) >> 8);
        poll_us(3000);
        poll_frames(1);
        uint16_t n = fpga_read(0x19);
        struct scope_window w;
        scope_window(&w);
        double clocks = w.col_s * 125e6;  // a column
        // The crossing of the level, then the sine about it
        double amp = 80.0 * (int16_t)fpga_read(0x64) / 1024, cross = asin(10 / amp) / (2 * M_PI) * sig[0].period;
        if (cases[k].falling) cross = sig[0].period / 2 - cross;
        unsigned bad = 0, worst = 0;
        for (int at = 0; at < 2 * 299; at++) {  // each of the next two pictures, of all the records in it
            int c = at % 299;
            if (!c) poll_frames(1);
            const uint16_t *px = gw_panel_frame();
            int mx = -200, mn = 200;
            for (int s = -4; s <= 8; s++) {  // the pen is 3 pixels wide: the columns either side reach in
                double v = amp * sin(2 * M_PI * (cross + (c - 148.5 + s / 4.0) * clocks) / sig[0].period);
                mx = (int)ceil(v) > mx ? (int)ceil(v) : mx;
                mn = (int)floor(v) < mn ? (int)floor(v) : mn;
            }
            bool seen = false;
            unsigned out = 0;
            for (int y = 20; y < 220; y++) {
                if (px[y * 320 + 12 + c] != 0xF800 && px[y * 320 + 12 + c] != 0x7800) continue;
                int above = 119 - mx - 1 - y, below = y - (119 - mn + 1);
                int o = above > below ? above : below;
                seen = seen || o <= 0;
                if (o > 0 && (unsigned)o > out) out = (unsigned)o;
            }
            bad += !seen;
            worst = out > worst ? out : worst;
        }
        n = (uint16_t)(fpga_read(0x19) - n);
        printf("timebase %u, %u channels, %s: %u records in 2 frames, %u columns without the trace, %u rows off at most\n",
               cases[k].tb, cases[k].two ? 2 : 1, cases[k].falling ? "falling" : "rising", n, bad, worst);
        CHECK(is_live() && n >= 10 && bad == 0 && worst <= 4);
    }
}

// ---- a Stop at any moment ----

#define STOP_PERIOD 8009U  // longer than a record: a torn one can't match

// The record's values against the stream: whole, from one capture, its trigger where the stream crosses the level
static void whole_record(double per_value, unsigned k) {
    int trim = (int16_t)fpga_read(0x64), clip = fpga_read(0x67) & 0xFF;
    struct scope_window w;
    scope_window(&w);
    CHECK(deep_read(1, rec1, DEEP_LEN) == (int)DEEP_LEN);
    unsigned best = DEEP_LEN + 1;
    double t0 = 0;
    unsigned period = (unsigned)sig[0].period, step = (unsigned)per_value;  // whole clocks, both
    static int want[STOP_PERIOD];  // the scaled stream's one period: a sine for each comparison took most of the test
    CHECK(period == STOP_PERIOD && step == per_value);
    for (unsigned t = 0; t < STOP_PERIOD; t++) {
        int s = sample(0, t);
        s = s > clip ? clip : s < -clip ? -clip : s;
        want[t] = (s * trim) >> 10;
    }
    for (unsigned o = 0; o < STOP_PERIOD && best; o++) {
        unsigned bad = 0;
        for (unsigned i = 0; i < DEEP_LEN && bad < best; i++) bad += rec1[i] != want[(o + i * step) % STOP_PERIOD];
        if (bad < best) best = bad, t0 = o;
    }
    double at = (wave(0, t0 + w.trig * per_value) * trim) / 1024;
    double slope = wave(0, t0 + (w.trig + 1) * per_value) - wave(0, t0 + (w.trig - 1) * per_value);
    bool ok = best == 0 && fabs(at - 10) < 3 && slope > 0;
    if (!ok) printf("stop %u: %u values differ, the stream at the trigger %.1f, slope %.1f\n", k, best, at, slope);
    CHECK(ok);
}

static void stops(void) {
    boot();
    scope_set_depth(8000);
    sig[0] = (struct sig){.period = STOP_PERIOD, .amp = 100, .phase = 13};
    struct scope_info si;
    unsigned live = 0;
    for (unsigned k = 0; k < 60; k++) {
        bool two = k % 3 == 1;
        unsigned tb = k % 4 == 3 ? 10 : 9;  // 125 and 62.5 MS/s
        scope_set_display(2, two);
        scope_set_timebase(tb);
        scope_set_sweep(k % 5 == 4 ? SCOPE_SWEEP_AUTO : SCOPE_SWEEP_NORMAL);
        poll_us(2000);
        gw_run_clocks((uint64_t)(test_rand() % 30000));  // also with no poll before it
        live += is_live();
        bool soon = k % 2;
        if (soon) scope_stop_now();
        else scope_run(false);
        uint64_t end = gw_time_ns() + 50000000U;
        do scope_poll();
        while ((scope_info(&si), si.running) && gw_time_ns() < end);
        CHECK(!si.running);
        uint16_t n = fpga_read(0x19);
        whole_record(tb == 10 ? 2 : 1, k);
        if (k % 10 == 9) {  // and its picture: drawn alone, nothing after it
            for (unsigned f = 0; f < 3 && !(fpga_read(0xD0) & 0x40); f++) poll_frames(1);
            CHECK(fpga_read(0xD0) & 0x40);
        }
        CHECK(fpga_read(0x19) == n);
    }
    printf("60 stops, %u of them in captures that follow by themselves\n", live);
    CHECK(live == 60);
}

// With no record to keep (after roll) a Stop waits for one, in captures that follow by themselves too, and that ends it
static void stop_waits(void) {
    boot();
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    CHECK(scope_set_roll(SCOPE_ROLL_ON) && scope_set_timebase(20));
    poll_ms(5);
    sig[0].amp = 0;  // no trigger
    scope_set_roll(SCOPE_ROLL_AUTO);
    scope_set_timebase(9);
    poll_ms(2);
    struct scope_info si;
    scope_run(false);
    poll_ms(2);
    scope_info(&si);
    CHECK(is_live() && si.running && si.stopping);
    sig[0].amp = 50;
    poll_ms(2);
    scope_info(&si);
    uint16_t n = fpga_read(0x19);
    poll_ms(1);
    CHECK(!si.running && !si.stopping && fpga_read(0x19) == n);
}

// Stopped, the trigger's place in the record to a part of a value: ACQ_PLACE as the MCU takes it (the panel's is place())
static void stop_place(void) {
    boot();
    scope_set_depth(8000);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    double worst = 0;
    for (unsigned k = 0; k < 16; k++) {
        bool two = k & 1, falling = k & 2;
        sig[0] = (struct sig){.period = k & 4 ? 36.7 : 61.7, .amp = 80};
        scope_set_display(2, two);
        scope_set_edge(falling);
        scope_set_timebase(k & 8 ? 3 : 0);
        half_b = -(int8_t)(fpga_read(0x66) >> 8);
        scope_run(true);
        poll_us(500);
        CHECK(is_live());
        scope_stop_now();
        struct scope_window w;
        scope_window(&w);
        int n = deep_read(1, rec1, DEEP_LEN);
        CHECK(n > 4000);
        // The sine fitted to the record, then its distance from the level at the trigger, in values
        double turn = 2 * M_PI * 125e6 / w.rate_hz / sig[0].period, s = 0, c = 0;
        for (int i = 0; i < n; i++) s += rec1[i] * sin(turn * i), c += rec1[i] * cos(turn * i);
        s *= 2.0 / n, c *= 2.0 / n;
        double v = s * sin(turn * w.trig) + c * cos(turn * w.trig), slope = turn * (s * cos(turn * w.trig) - c * sin(turn * w.trig));
        double off = fabs((v - 10) / slope);
        if (off > 0.3 || (slope < 0) != falling)
            printf("stop %u: %.2f values from the crossing, slope %.1f\n", k, off, slope);
        CHECK(off <= 0.3 && (slope < 0) == falling);
        worst = off > worst ? off : worst;
    }
    printf("16 stops: the trigger %.2f values from the crossing at most\n", worst);
}

// ---- the captures a second ----

static void poll_records(unsigned n) {
    uint16_t from = fpga_read(0x19);
    uint64_t end = gw_time_ns() + 300000000U;
    while ((uint16_t)(fpga_read(0x19) - from) < n && gw_time_ns() < end) scope_poll();
}

// 1 and 2 ms/div, captures longer than a frame: the trace and its extremes in every frame, a Stop's answer and record,
// an attenuator step's rest, Normal's wait from the arming
static void slow(void) {
    for (unsigned tb = 16; tb <= 17; tb++) {
        boot();
        sig[0] = (struct sig){.period = 250000, .amp = 50};  // 2 ms
        scope_set_timebase(tb);
        scope_set_sweep(SCOPE_SWEEP_NORMAL);
        unsigned per_cap = tb == 16 ? 8 : 15, empty = 0, off = 0, jumps = 0;  // frames of the quick model a capture takes
        poll_records(2);
        poll_frames(1);
        CHECK(is_live());
        struct scope_meas m0;
        scope_measure(1, &m0);
        CHECK(abs(m0.max - 50) < 5 && abs(m0.min + 50) < 5);  // the trims' gain in it
        for (unsigned f = 0; f < per_cap + 4; f++) {
            poll_frames(1);
            struct scope_meas m;
            scope_measure(1, &m);
            off += abs(m.max - m0.max) > 1 || abs(m.min - m0.min) > 1;
            const uint16_t *px = gw_panel_frame();
            unsigned cols = 0;
            for (unsigned x = 12; x < 312; x++) {
                bool on = false;
                for (unsigned y = 60; y < 180 && !on; y++) on = px[y * 320 + x] == 0xF800;
                cols += on;
            }
            empty += cols < 298;
        }
        int8_t pts[SCOPE_SCREEN_POINTS];
        uint64_t t = gw_time_ns();
        CHECK(scope_read_screen(1, pts, SCOPE_SCREEN_POINTS) == (int)SCOPE_SCREEN_POINTS && gw_time_ns() - t < 200000U);
        uint16_t n;
        for (unsigned k = 0; k < 2; k++) {  // at any place of a capture
            if (k) scope_run(true);
            poll_records(1);
            gw_run_us(1000 + test_rand() % (tb == 16 ? 15000U : 30000U));
            t = gw_time_ns();
            scope_run(false);
            struct scope_info si;
            scope_info(&si);
            CHECK(!si.running && !si.stopping && gw_time_ns() - t < 100000U && scope_has_record());
            CHECK(deep_read(1, rec1, DEEP_LEN) == (int)DEEP_LEN);
            for (unsigned i = 1; i < DEEP_LEN; i++) jumps += abs(rec1[i] - rec1[i - 1]) > 2;
            scope_deep_restore();
            n = fpga_read(0x19);
            poll_frames(3);
            CHECK(fpga_read(0x19) == n && (fpga_read(0xD0) & 0xC0) == 0xC0);  // the picture stays
        }
        unsigned waits = 0;
        if (tb == 16) {
            printf("1 ms/div: %u frames without the trace, %u with other extremes, %u jumps in 2 records\n", empty, off, jumps);
            CHECK(empty == 0 && off == 0 && jumps == 0);
            gw_close();
            continue;
        }
        // An attenuator step: the next capture only after its 100 ms
        scope_run(true);
        poll_records(1);
        CHECK(scope_set_range_ch(1, 5));
        n = fpga_read(0x19);
        poll_ms(95);
        CHECK(fpga_read(0x19) == n);
        poll_records(2);
        CHECK(fpga_read(0x19) != n && is_live());
        // A trigger each 27 ms, 22 of them armed, where Normal says it waits after 29 (the quick model's 100)
        sig[0] = (struct sig){.period = 3375000, .amp = 50};
        poll_records(2);
        uint64_t end = gw_time_ns() + 60000000U;
        while (gw_time_ns() < end) {
            scope_poll();
            struct scope_info si;
            scope_info(&si);
            waits += si.state != SCOPE_TRIG;
        }
        printf("2 ms/div: %u frames without the trace, %u with other extremes, %u jumps in 2 records, %u polls \"waiting\"\n", empty,
               off, jumps, waits);
        CHECK(empty == 0 && off == 0 && jumps == 0 && waits == 0);
        scope_set_timebase(18);
        CHECK(!(fpga_read(0x11) & 0x80));  // 5 ms/div: DIV past 255
    }
}

// Persistence there: a pulse of one capture stays in the band, and Clear display takes it out
static void slow_persist(void) {
    persist_on();
    spike_len = 4000;
    scope_set_timebase(17);
    poll_records(2);
    CHECK(is_live());
    timer_passes(230);
    leave_slow_spike();
    scope_clear_display();
    poll_records(1);
    poll_frames(2);
    CHECK(!dim_spike() && !spike_shown() && is_live() && fpga_read(0xDC) == 1);
    spike_len = 4;
}

static void rate(void) {
    boot();
    static const struct {
        unsigned tb;
        bool live;
        unsigned least;  // a second, with the whole memory and this signal's trigger
        const char *what;
    } cases[] = {{0, true, 7000, "5 ns"},   {6, true, 7000, "500 ns"}, {9, true, 7000, "5 us"},
                 {10, true, 3600, "10 us"}, {11, true, 1800, "20 us"}, {12, true, 700, "50 us"},
                 {13, true, 350, "100 us"}, {14, true, 170, "200 us"}, {15, true, 65, "500 us"},
                 {16, true, 40, "1 ms"},    {17, true, 24, "2 ms"}};
    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        scope_set_timebase(cases[k].tb);
        scope_set_sweep(SCOPE_SWEEP_NORMAL);
        poll_us(5000);
        // From a record's end to another's, a frame or two records later: the passes a frame draws are in it
        uint64_t limit = gw_time_ns() + 400000000U, t = 0;
        uint16_t n = fpga_read(0x19), from = n;
        for (;;) {
            scope_poll();
            uint64_t now = gw_time_ns();
            uint16_t c = fpga_read(0x19);
            if (now > limit) break;
            if (c == n) continue;
            n = c;
            if (!t) t = now, from = c;
            else if (now - t >= 15048000U && (uint16_t)(c - from) >= 2) break;
        }
        double per_s = t ? (uint16_t)(n - from) * 1e9 / (double)(gw_time_ns() - t) : 0;
        printf("%6s/div: %5.0f captures a second%s\n", cases[k].what, per_s, is_live() ? "" : ", started by the MCU");
        CHECK(is_live() == cases[k].live && per_s >= cases[k].least);
    }
}

// The time between captures, across frames' changes: no picture's last pass holds one up (it did by 14,000 clocks of the
// quick model's, 2026-12-20). Both depths, averaging, segments and persistence at 5 us/div
static void spacing(void) {
    boot();
    scope_set_timebase(9);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    for (unsigned k = 0; k < 5; k++) {
        if (k == 1) scope_set_display(2, true);
        if (k == 2) CHECK(scope_set_display(2, false) && scope_set_acq(SCOPE_ACQ_AVG) && scope_set_averages(2));
        if (k == 3) CHECK(scope_set_acq(SCOPE_ACQ_SAMPLE) && scope_set_segments_n(4) && scope_set_segments(true));
        if (k == 4) CHECK(scope_set_segments(false) && scope_set_persist(true));
        scope_run(true);
        poll_frames(3);
        uint64_t least = ~0ULL, most = 0, at = 0;
        uint8_t reg = k == 2 ? 0x29 : 0x19;  // averaging: AVG_COUNT, a capture each
        uint16_t n = fpga_read(reg);
        unsigned count = 0;
        for (uint32_t f = gw_panel_frames(); gw_panel_frames() < f + 6;) {
            scope_poll();
            uint16_t c = fpga_read(reg);
            if (c == n) continue;
            uint64_t now = gw_clocks();
            if (at && c == (uint16_t)(n + 1)) {
                least = now - at < least ? now - at : least;
                most = now - at > most ? now - at : most;
            }
            n = c, at = now, count++;
        }
        printf("spacing %u: %u records over 6 frames, %llu to %llu clocks apart\n", k, count, (unsigned long long)least,
               (unsigned long long)most);
        CHECK(count > 100 && most < least + least / 4);
    }
}

int main(int argc, char **argv) {
    static const struct {
        const char *name;
        void (*run)(void);
    } parts[] = {{"glitch", glitch}, {"kept", kept}, {"kept_edges", kept_edges}, {"persist", persist}, {"persist_moves", persist_moves},
                 {"persist_settings", persist_settings},
                 {"older_glitch", older_glitch}, {"place", place}, {"stops", stops},
                 {"stop_waits", stop_waits}, {"stop_place", stop_place}, {"rate", rate},
                 {"slow", slow}, {"slow_persist", slow_persist}, {"spacing", spacing}};
    unsigned ran = 0;
    setvbuf(stdout, NULL, _IOLBF, 0);  // a part takes up to a minute or two
    for (unsigned i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        bool want = argc < 2;
        for (int k = 1; k < argc; k++) want = want || !strcmp(argv[k], parts[i].name);
        if (!want) continue;
        ran++;
        parts[i].run();
        CHECK(gw_bus_errors() == 0);
        printf("%s: %llu clocks (%.2f ms model time)\n", parts[i].name, (unsigned long long)gw_clocks(),
               (double)gw_time_ns() / 1e6);
        gw_close();
    }
    CHECK(ran == (argc < 2 ? sizeof parts / sizeof parts[0] : (unsigned)argc - 1U));
    printf("gw_fast: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
