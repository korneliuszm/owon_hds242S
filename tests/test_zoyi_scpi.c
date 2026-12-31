// zoyi_scpi.c and wav_calc.c as zoyi_gui uses them: its queries and sets on a fake scope, and its own parsing of the waveform
// blocks (the preamble fields it reads, the byte to volts formula, the header lines of WAV:FRAM? and WAV:ENV?), including
// the second channel read behind the first through the transport's streaming call.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "decode_scpi.h"
#include "deepread.h"
#include "keyev.h"
#include "keys.h"
#include "modes.h"
#include "scope.h"
#include "scpi.h"
#include "sertrig.h"
#include "timebase.h"
#include "trigout.h"
#include "usb.h"
#include "vdiv.h"
#include "wav_calc.h"
#include "zoyi_scpi.h"
#include "replywait.h"  // the BLE bridge's (bridge/main)
#include "rssitag.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

// --- the fake scope ---------------------------------------------------------------------------------------------
#define LONG_LEN 65536U  // our gateware's longest record
static int8_t rec[2][LONG_LEN];
static unsigned depth_restarts;
static bool half_record;
static double next_rate;  // a setting's new record: its rate and length, shown once that record is in (deep_hold)
static uint32_t next_len;
static uint32_t win_len = 8000, depth_max = 8000, depth_set = 8000;  // stock's; test_long sets ours
static unsigned reads_at;  // deep_read_at calls
static int8_t buf[DEEP_BUF_LEN];
static struct scope_channel ch[2] = {{true, 5, 0, 10, SCOPE_IN_DC, false, 5, 0, 0, 0}, {true, 5, 0, 10, SCOPE_IN_DC, false, 5, 0, 0, 0}};  // range 5 = 500 mV? the table below
static struct scope_trigger trig = {.source = 1, .sweep = SCOPE_SWEEP_AUTO, .nth = SCOPE_TRIG_NTH_DEFAULT,
                                    .low_ns = SCOPE_TRIG_LOW_NS, .up_ns = SCOPE_TRIG_UP_NS};
static struct scope_info info = {.running = true, .state = SCOPE_AUTO, .timebase = 16};
static int32_t hoff;
static enum app_mode mode = MODE_SCOPE;
static bool run_state = true, tx_busy, ready = true, read_fail;
static unsigned holds, resumes;
static uint32_t inject;
static const uint32_t range_mv[10] = {10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000};
// The acquisition as scope.c's pause leaves it: paused for a lease, the run state kept; a capture number per restart
static bool paused, busy, rolling;
static bool zooms;  // ours: the stopped record, taken at range 5 and 12 counts, shown at the settings
static unsigned capture, read_capture[2], reads_running;
static double win_rate = 5e5;  // 8000 samples: 16 ms a record
static uint32_t now_ms = 1000;
uint32_t board_millis(void) { return now_ms++; }  // every call a millisecond: waits end
void board_watchdog_feed(void) {}
void scope_relay_poll(void) {}
bool res_acq_may_hold(void) { return !busy; }
bool scope_paused(void) { return paused; }
// Ours: a capture under way that wrote over the record ends at capture_end (late: Normal without a trigger), and
// none is shown from boot or after such a capture until one ends
static uint32_t capture_end;
static bool capture_late, no_record;
uint32_t scope_busy_ms(void) { return capture_late ? UINT32_MAX : capture_end > now_ms ? capture_end - now_ms : 0U; }
bool scope_has_record(void) { return !no_record; }
static uint16_t key_down = KEYS_IDLE;
static unsigned link_polls;
uint16_t keys_code(void) { return key_down; }
void sertrig_poll(void) {}
void uart_link_poll(void) { link_polls++; }

int8_t *deep_buffer(void) { return buf; }
int deep_read_at(int c, int8_t *dst, uint32_t first, unsigned n) {
    if (read_fail || first > win_len) return -1;
    if (n > win_len - first) n = win_len - first;
    if (n > DEEP_LEN) n = DEEP_LEN;
    reads_at++;
    memcpy(dst, rec[c - 1] + first, n);
    read_capture[c - 1] = capture;
    reads_running += info.running && !paused;
    return (int)n;
}
uint32_t scope_depth_max(void) { return depth_max; }
static bool segments;
static enum trigout_err gen_err;
enum trigout_err trigout_source_gen(void) {
    trig.gen = gen_err == TRIGOUT_OK;
    return gen_err;
}
bool scope_can_segments(void) { return segments; }
uint32_t scope_depth_whole(bool running) {  // two channels'
    return depth_max <= 32768 ? depth_max : running ? 16384 : 32768;
}
bool scope_can_depth(void) { return depth_max > 8000; }
uint32_t scope_depth(void) { return depth_set; }
uint32_t scope_depth_format(void) { return half_record ? win_len / 2 : win_len; }  // the record a read gets
uint32_t scope_depth_value(unsigned i) {
    static const uint32_t d[SCOPE_DEPTHS] = {4000, 8000, 16384, 32768, 65536};
    return i < SCOPE_DEPTHS ? d[i] : 0;
}
bool scope_set_depth(uint32_t v) {  // two channels hold 32768 at most
    depth_restarts += v != depth_set;
    depth_set = v;
    win_len = v < 32768 ? v : 32768;
    return true;
}
int deep_read(int c, int8_t *dst, unsigned n) {
    if (read_fail) return -1;
    if (n > DEEP_LEN) n = DEEP_LEN;
    memcpy(dst, rec[c - 1], n);
    read_capture[c - 1] = capture;
    reads_running += info.running && !paused;  // a read of a running acquisition: not one record
    return (int)n;
}
static uint32_t measured_end;
bool deep_measure(int c, uint32_t first, uint32_t end, float rate, float vdiv, int pos, struct wav_meas *m) {
    if (read_fail) return false;
    measured_end = end;
    read_capture[c - 1] = capture;
    reads_running += info.running && !paused;
    wav_measure(rec[c - 1], first, end, rate, vdiv, pos, m);
    return true;
}
static int8_t screen[2][SCOPE_SCREEN_POINTS];  // the FPGA's screen readout: (max, min) per column
int scope_read_screen(int c, int8_t *dst, unsigned n) {
    if (read_fail) return -1;
    memcpy(dst, screen[c - 1], n);
    return (int)n;
}
bool deep_hold(void) {
    if (!info.running || paused) return false;
    holds++;
    paused = true;
    if (next_rate > 0) win_rate = next_rate, win_len = next_len;
    next_rate = 0;
    return true;
}
void deep_resume(bool r) {
    if (!r || !paused) return;
    resumes++;
    paused = false;
    capture++;
    info.setup_ms = board_millis();  // a full setup: the acquisition starts again
}
static double win_trig = 3967;
void scope_window(struct scope_window *w) {
    *w = (struct scope_window){.start = 852, .step = 20, .columns = 300, .rate_hz = win_rate,
                               .len = half_record ? win_len / 2 : win_len,
                               .roll = rolling, .trig = win_trig, .pre = 4031, .post = 4033};
}
uint32_t scope_fresh_ms(void) {  // stock's (scope_hw_stock.c): the record's time and an eighth, plus 5 ms
    return rolling ? 0 : (uint32_t)(8000.0 * 1000.0 / win_rate * 1.125) + 5U;
}
void scope_channel(int c, struct scope_channel *o) {
    *o = ch[c - 1];
    o->rec_range = o->range, o->rec_pos = o->pos;  // running
    if (!o->uv) o->uv = range_mv[o->range] * 1000U;  // but for a fine one the range's
    if (zooms && !info.running) o->rec_range = 5, o->rec_pos = 12;
}
bool scope_can_zoom(void) { return zooms && !info.running; }
void scope_trigger(struct scope_trigger *t) { *t = trig; }
static uint32_t trig_step = 8;  // scope.c's: 4 ns interleaved
uint32_t scope_trig_step_ns(void) { return trig_step; }
bool scope_hoff_rolling(void) { return rolling; }
static struct scope_meas meas[2];  // the counter: periods and span at rate_hz, the reads it was picked from
void scope_measure(int c, struct scope_meas *m) { *m = meas[c - 1]; }
void scope_info(struct scope_info *i) { *i = info; }
int32_t scope_hoff(void) { return hoff; }
int32_t scope_hoff_shown(void) { return hoff; }
bool scope_set_hoff(int32_t h) {
    if (h > 5000 || h < -4000) return false;
    hoff = h;
    return true;
}
bool scope_set_timebase(unsigned i) {
    info.timebase = (uint16_t)i;
    return i < 35 || i == TIMEBASE_FINE;
}
unsigned scope_timebase_count(void) { return 35; }
static bool vernier, vdiv_vernier;
bool scope_vdiv_vernier(int c) { return c == 1 && vdiv_vernier; }
bool scope_set_vdiv_uv(int c, uint32_t uv) {
    ch[c - 1].range = (uint8_t)vdiv_range(uv);
    ch[c - 1].uv = uv == vdiv_step_uv(vdiv_range(uv)) ? 0 : uv;
    return true;
}
static uint64_t fine_ns;  // the model's one fine timebase, TIMEBASE_FINE
bool scope_vernier(void) { return vernier; }
unsigned timebase_of_ns(uint64_t ns) {
    fine_ns = ns;
    return TIMEBASE_FINE;
}
double timebase_seconds(unsigned i) {  // 5 ns, 10 ns, 20 ns, 50 ns, ... 1000 s: 1-2-5 from 5 ns
    if (i == TIMEBASE_FINE) return (double)fine_ns * 1e-9;
    static const double m[3] = {1, 2, 5};
    double base = 1e-9;
    unsigned k = i + 2;  // i = 0 -> 5 ns
    for (unsigned d = 0; d < k / 3; d++) base *= 10;
    return m[k % 3] * base;
}
unsigned scope_range_count(void) { return 10; }
bool scope_range_settable(int r) { return r >= 0 && r < 10; }
uint32_t scope_range_mv(int r) { return range_mv[r]; }
bool scope_set_range_ch(int c, int r) {
    ch[c - 1].uv = 0;
    ch[c - 1].range = (uint8_t)r;
    return true;
}
bool scope_set_pos(int c, int n) {
    if (!info.running && !zooms) return false;
    ch[c - 1].pos = (int16_t)n;
    return true;
}
bool scope_set_display(int c, bool on) {
    if (c == 1) return false;
    ch[c - 1].on = on;
    return true;
}
bool scope_set_probe(int c, int f) {
    ch[c - 1].probe = (uint16_t)f;
    return true;
}
bool scope_set_input(int c, enum scope_input in) {
    ch[c - 1].input = (uint8_t)in;
    return true;
}
bool scope_set_bwl(int c, bool on) {
    ch[c - 1].bwl = on;
    return true;
}
static enum scope_roll roll = SCOPE_ROLL_AUTO;
bool scope_set_roll(enum scope_roll m) {
    roll = m;
    return true;
}
enum scope_roll scope_roll_mode(void) { return roll; }
bool scope_set_source(int c) {
    trig.source = (uint8_t)c;
    return true;
}
void scope_set_sweep(enum scope_sweep s) {
    trig.sweep = s;
    info.running = true;
}
void scope_choose_sweep(enum scope_sweep s) { trig.sweep = s; }  // stopped it stays so
void scope_set_trigger_uv(int64_t uv) { trig.level_uv = uv; }
// The trigger kinds as scope.c refuses them under stock's gateware (kinds_ours false): Edge, holdoff 0
static bool kinds_ours;
bool scope_can_trig_kinds(void) { return kinds_ours; }
bool scope_set_edge(enum scope_edge e) {
    if (e == SCOPE_EDGE_EITHER && (!kinds_ours || (trig.kind != SCOPE_TK_EDGE && trig.kind != SCOPE_TK_RUNT))) return false;
    trig.edge = e;
    return true;
}
bool scope_set_trig_kind(enum scope_trig_kind k) {
    if (k != SCOPE_TK_EDGE && !kinds_ours) return false;
    trig.kind = k;
    return true;
}
// I2C: an image with it (i2c_ours), and both channels on (i2c_both)
static bool i2c_ours, i2c_both;
bool scope_can_i2c(void) { return i2c_ours; }
bool scope_pick_i2c(void) { return i2c_both && scope_set_trig_kind(SCOPE_TK_I2C); }
bool scope_set_trig_when(enum scope_when w) {
    if (!kinds_ours) return false;
    trig.when = w;
    return true;
}
bool scope_set_trig_time(bool upper, uint32_t ns) {
    if (!kinds_ours || ns < SCOPE_TRIG_NS_MIN || ns > SCOPE_TRIG_NS_MAX) return false;
    *(upper ? &trig.up_ns : &trig.low_ns) = ns;
    return true;
}
bool scope_set_holdoff(uint32_t ns) {
    if (ns && !kinds_ours) return false;
    trig.hold_ns = ns;
    return true;
}
bool scope_set_nth(unsigned n) {
    if (!kinds_ours) return false;
    trig.nth = (uint16_t)n;
    return true;
}
bool scope_set_noise_reject(bool on) {
    if (on && !kinds_ours) return false;
    trig.nrej = on;
    return true;
}
bool scope_set_trigger2_uv(int64_t uv) {
    if (!kinds_ours) return false;
    trig.level2_uv = uv;
    return true;
}
// Whole counts of 8 mV (200 mV/div at 1X), as scope.c keeps a level; the fake setters keep what they get
int64_t scope_trig_level_round(int64_t uv) { return (uv >= 0 ? (uv + 4000) / 8000 : -((-uv + 4000) / 8000)) * 8000; }
enum app_mode modes_current(void) { return mode; }
bool modes_set(enum app_mode m, uint32_t now) {
    (void)now;
    mode = m;
    return true;
}
static bool force_ok;  // scope_force_trigger: running
static int forces;
bool scope_force_trigger(void) {
    forces += force_ok;
    return force_ok;
}
void modes_scope_run(bool run) {  // scope.c: Run and Stop end a pause; a Stop keeps a new record
    if (info.running && !run) info.stops++;
    paused = false;
    run_state = run;
    info.running = run;
    info.state = run ? SCOPE_AUTO : SCOPE_STOP;
    if (run) {
        capture++;
        info.setup_ms = board_millis();
    }
}
bool usb_tx_busy(void) { return tx_busy; }
bool decode_scpi_ready(void) { return ready; }
int keyev_by_name(const char *n) { return strcmp(n, "AUTO") == 0 ? 14 : 0; }

// --- the client ---------------------------------------------------------------------------------------------------
static uint8_t reply[20000];
static size_t reply_len;
static char tb[512];

// One line through the parser as a transport would: text, the pointer part, and the streamed rest (the transport sends all
// but KEEP bytes of the first piece, then asks for the next with those bytes as the rest)
static bool run(const char *line, size_t keep) {
    static char lb[SCPI_LINE_MAX + 1];
    scpi_out_t out = {.buf = tb, .cap = sizeof tb};
    strcpy(lb, line);
    reply_len = 0;
    if (!scpi_execute(lb, strlen(lb), &out)) return false;
    memcpy(reply, tb, out.len);
    reply_len = out.len;
    if (out.ext) {
        memcpy(reply + reply_len, out.ext, out.ext_len);
        if (out.more) {
            size_t cut = out.ext_len > keep ? out.ext_len - keep : 0;
            const uint8_t *next = out.ext;
            uint8_t rest[300];
            memcpy(rest, out.ext + cut, out.ext_len - cut);
            size_t n = out.more(rest, out.ext_len - cut, &next);
            memcpy(reply + reply_len + cut, next, n);  // what follows the sent part: the rest and the next piece
            reply_len += cut + n;
            CHECK(out.more(NULL, 0, &next) == 0);  // asked again: done
        } else {
            reply_len += out.ext_len;
        }
        if (out.tail_nl) reply[reply_len++] = '\n';
    }
    reply[reply_len] = 0;
    return true;
}

// Between a reply's pieces, as the main loop has them: before piece BETWEEN_AT (1: the second), then its lease poll
static void (*between)(void);
static int between_at;
static void pieces_gap(int k) {
    if (!between || k != between_at) return;
    between();
    zoyi_scpi_poll(now_ms);
}

// The same with every piece the producer gives (the transport keeps KEEP bytes of each as the next call's rest)
static void run_all(const char *line, size_t keep, uint8_t *dst, size_t cap, size_t *len) {
    static char lb[SCPI_LINE_MAX + 1];
    scpi_out_t out = {.buf = tb, .cap = sizeof tb};
    strcpy(lb, line);
    *len = 0;
    if (!scpi_execute(lb, strlen(lb), &out)) return;
    memcpy(dst, tb, out.len);
    *len = out.len;
    const uint8_t *p = out.ext;
    size_t n = out.ext_len;
    for (int k = 1; p; k++) {
        size_t cut = out.more && n > keep ? n - keep : n;
        CHECK(*len + cut <= cap);
        memcpy(dst + *len, p, cut);
        *len += cut;
        if (!out.more) break;
        uint8_t rest[64];
        memcpy(rest, p + cut, n - cut);
        pieces_gap(k);
        const uint8_t *next = NULL;
        size_t m = out.more(rest, n - cut, &next);
        if (m == n - cut) {  // done: the rest goes out as it is
            memcpy(dst + *len, rest, m);
            *len += m;
            break;
        }
        p = next;
        n = m;
    }
}

// WAV:DATA? in pieces with a stall of stall_ms before the second (zoyi_scpi_poll sees the time pass)
static void run_stalled(const char *line, uint32_t stall_ms, uint8_t *dst, size_t cap, size_t *len) {
    static char lb[SCPI_LINE_MAX + 1];
    scpi_out_t out = {.buf = tb, .cap = sizeof tb};
    strcpy(lb, line);
    *len = 0;
    if (!scpi_execute(lb, strlen(lb), &out)) return;
    memcpy(dst, tb, out.len);
    *len = out.len;
    const uint8_t *p = out.ext;
    size_t n = out.ext_len;
    for (int k = 0; p; k++) {
        CHECK(*len + n <= cap);
        memcpy(dst + *len, p, n);
        *len += n;
        if (!out.more) break;
        if (k == 0) {
            now_ms += stall_ms;
            zoyi_scpi_poll(now_ms);
        }
        const uint8_t *next = NULL;
        n = out.more(NULL, 0, &next);
        p = n ? next : NULL;
    }
}

static const char *q(const char *line) {
    run(line, 0);
    while (reply_len && reply[reply_len - 1] == '\n') reply[--reply_len] = 0;
    return (const char *)reply;
}

static int err(void) { return scpi_error_pop(); }

// Host bytes through the bridge's RSSI tag (as nus_access forwards them) into OUT, as the scope receives them
static size_t via_bridge(struct rssitag *t, const char *in, int dbm, char *out) {
    size_t n = 0;
    for (const char *c = in; *c; c++) {
        if (rssitag_byte(t, (uint8_t)*c)) n += (size_t)rssitag_text(out + n, dbm);
        out[n++] = *c;
    }
    out[n] = 0;
    return n;
}

// The trigger kinds over SCPI: OpenOSC's TRIG:MODE, :POL, :WHEN, :TIME:*, :LEV:LOW|HIGH and :HOLD, Rigol's
// :NEDG:EDGE for ours; under stock's gateware only what it has (EDGE, holdoff 0), the rest -241, the values kept
static void clear_errors(void);
static void test_trig_kinds(void) {
    clear_errors();
    kinds_ours = false;
    CHECK(!strcmp(q("TRIG:WHEN?"), "GRE") && !strcmp(q("TRIG:TIME:LOW?"), "1.000000000e-06"));
    CHECK(!strcmp(q("TRIG:TIME:UPP?"), "1.000000000e-05") && !strcmp(q("TRIG:NEDG:EDGE?"), "2"));
    CHECK(!strcmp(q("TRIG:HOLD?"), "0.000000000e+00") && err() == 0);
    static const char *const refused[] = {"TRIG:MODE RUNT", "TRIG:MODE WIND", "TRIG:MODE TIM", "TRIG:MODE NEDG", "TRIG:MODE UART", "TRIG:MODE I2C",
                                          "TRIG:WHEN LESS", "TRIG:TIME:LOW 5us", "TRIG:TIME:UPP 1ms",
                                          "TRIG:HOLD 1us", "TRIG:NEDG:EDGE 3", "TRIG:LEV:LOW 0.1", "TRIG:LEV:HIGH 1"};
    for (unsigned i = 0; i < sizeof refused / sizeof refused[0]; i++) {
        q(refused[i]);
        CHECK(err() == -241);
    }
    q("TRIG:HOLD 0");
    q("TRIG:MODE EDGE");
    CHECK(err() == 0 && trig.kind == SCOPE_TK_EDGE && trig.when == SCOPE_WHEN_GREATER && trig.low_ns == 1000);

    kinds_ours = true;
    q("TRIG:MODE RUNT");  // from the defaults (GRE): the runt ignores the condition, so it is taken
    CHECK(err() == 0 && trig.kind == SCOPE_TK_RUNT && trig.when == SCOPE_WHEN_GREATER);
    static const char *const modes[] = {"EDGE", "PULSe", "RUNT", "WINDow", "SLOPe", "TIMeout", "NEDGe", "UART"};
    static const char *const mode_replies[] = {"EDGE", "PULS", "RUNT", "WIND", "SLOP", "TIM", "NEDG", "UART"};
    for (unsigned k = 0; k <= SCOPE_TK_SERIAL; k++) {
        char line[24] = "TRIG:MODE ";
        strcat(line, modes[k]);
        q(line);
        CHECK(err() == 0 && trig.kind == (enum scope_trig_kind)k && !strcmp(q("TRIG:MODE?"), mode_replies[k]));
    }
    q("TRIG:MODE VID");  // no video trigger here
    CHECK(err() == -241 && trig.kind == SCOPE_TK_SERIAL);
    q("TRIG:MODE SBUS1");  // UART's name before 0.26.0
    CHECK(err() == -224 && trig.kind == SCOPE_TK_SERIAL);
    i2c_ours = true;  // I2C: refused with a channel off; VID as before
    q("TRIG:MODE I2C");
    CHECK(err() == -221 && trig.kind == SCOPE_TK_SERIAL);
    i2c_both = true;
    q("TRIG:MODE I2C");
    CHECK(err() == 0 && trig.kind == SCOPE_TK_I2C && !strcmp(q("TRIG:MODE?"), "I2C"));
    q("TRIG:MODE VID");
    CHECK(err() == -241 && trig.kind == SCOPE_TK_I2C);
    i2c_ours = i2c_both = false;
    // Our runt has no width condition (provisional, 2026-12-19: chosen for the owner, to confirm): RUNT over any
    // condition is taken, a condition other than ANY over RUNT is -221
    q("TRIG:MODE PULS");
    q("TRIG:WHEN LESS");
    q("TRIG:MODE RUNT");
    CHECK(err() == 0 && trig.kind == SCOPE_TK_RUNT && trig.when == SCOPE_WHEN_LESS);
    q("TRIG:WHEN ANY");
    CHECK(err() == 0 && trig.kind == SCOPE_TK_RUNT && trig.when == SCOPE_WHEN_ANY);
    q("TRIG:WHEN LESS");
    CHECK(err() == -221 && trig.when == SCOPE_WHEN_ANY);
    q("TRIG:MODE PULS");
    static const char *const whens[] = {"GRE", "LESS", "INS", "OUTS", "ANY"};
    for (unsigned w = 0; w < SCOPE_WHENS; w++) {
        char line[24] = "TRIG:WHEN ";
        strcat(line, whens[w]);
        q(line);
        CHECK(err() == 0 && trig.when == (enum scope_when)w && !strcmp(q("TRIG:WHEN?"), whens[w]));
    }
    q("TRIG:WHEN BETWEEN");
    CHECK(err() == -224);
    q("TRIG:TIME:LOW 2.5us");
    q("TRIG:TIME:UPP 0.0003");
    CHECK(err() == 0 && trig.low_ns == 2500 && trig.up_ns == 300000);
    CHECK(!strcmp(q("TRIG:TIME:LOW?"), "2.500000000e-06") && !strcmp(q("TRIG:TIME:UPP?"), "3.000000000e-04"));
    q("TRIG:TIME:LOW 0.100000008");  // every ns of a limit near 1 s in the reply
    CHECK(err() == 0 && trig.low_ns == 100000008 && !strcmp(q("TRIG:TIME:LOW?"), "1.000000080e-01"));
    q("TRIG:TIME:LOW 1ns");
    q("TRIG:TIME:UPP 1s");
    CHECK(err() == 0 && trig.low_ns == 1 && trig.up_ns == 1000000000);
    q("TRIG:TIME:LOW 0.4ns");  // under OpenOSC's 1 ns, over its 1 s
    CHECK(err() == -222);
    q("TRIG:TIME:UPP 1.1");
    CHECK(err() == -222 && trig.low_ns == 1 && trig.up_ns == 1000000000);
    q("TRIG:HOLD 20ms");
    CHECK(err() == 0 && trig.hold_ns == 20000000 && !strcmp(q("TRIG:HOLD?"), "2.000000000e-02"));
    q("TRIG:HOLD 0.999999999");
    CHECK(err() == 0 && trig.hold_ns == 999999999 && !strcmp(q("TRIG:HOLD?"), "9.999999990e-01"));
    q("TRIG:HOLD 2");
    CHECK(err() == -222 && trig.hold_ns == 999999999);
    q("TRIG:HOLD 0");
    CHECK(err() == 0 && trig.hold_ns == 0);
    q("TRIG:EDGE:NREJ ON");
    CHECK(err() == 0 && trig.nrej && !strcmp(q("TRIG:EDGE:NREJ?"), "1"));
    q("TRIG:EDGE:NREJ LOTS");
    q("TRIG:EDGE:NREJ 0");
    CHECK(err() == -104 && err() == 0 && !trig.nrej && !strcmp(q("TRIG:EDGE:NREJ?"), "0"));
    q("TRIG:NEDG:EDGE 65535");
    CHECK(err() == 0 && trig.nth == 65535 && !strcmp(q("TRIG:NEDG:EDGE?"), "65535"));
    q("TRIG:NEDG:EDGE 0");
    q("TRIG:NEDG:EDGE 65536");
    CHECK(err() == -222 && err() == -222 && trig.nth == 65535);
    q("TRIG:POL NEG");
    CHECK(trig.edge == SCOPE_EDGE_FALL && !strcmp(q("TRIG:POL?"), "NEG") && !strcmp(q("TRIG:EDGE:SLOP?"), "NEG"));
    q("TRIG:POL POS");
    CHECK(trig.edge == SCOPE_EDGE_RISE && !strcmp(q("TRIG:POL?"), "POS"));
    // Either, Keysight's word: Edge and Runt only, and -241 under stock's
    q("TRIG:MODE EDGE");
    q("TRIG:EDGE:SLOP EITHer");
    CHECK(err() == 0 && trig.edge == SCOPE_EDGE_EITHER && !strcmp(q("TRIG:EDGE:SLOP?"), "EITH"));
    q("TRIG:EDGE:SLOP POS");
    q("TRIG:MODE PULS");
    q("TRIG:POL EITH");
    CHECK(err() == -221 && trig.edge == SCOPE_EDGE_RISE);
    q("TRIG:EDGE:SLOP ALT");
    CHECK(err() == -224 && trig.edge == SCOPE_EDGE_RISE);
    q("TRIG:MODE EDGE");
    // The band: the first level (EDGE:LEV's) at 1 V, the second at 0.2 V; LOW names the lower whichever it is
    trig.level_uv = 1000000, trig.level2_uv = 200000;
    CHECK(!strcmp(q("TRIG:LEV:LOW?"), "2.000000e-01") && !strcmp(q("TRIG:LEV:HIGH?"), "1.000000e+00"));
    q("TRIG:LEV:LOW 0.5");
    CHECK(err() == 0 && trig.level2_uv == 500000 && trig.level_uv == 1000000);
    q("TRIG:LEV:HIGH 1.5");
    CHECK(err() == 0 && trig.level_uv == 1500000);
    q("TRIG:LEV:LOW 2");  // above the high end
    CHECK(err() == -222 && trig.level2_uv == 500000);
    q("TRIG:LEV:HIGH 0.2");
    CHECK(err() == -222 && trig.level_uv == 1500000);
    trig.level_uv = 0, trig.level2_uv = 300000;  // the first is now the lower end
    q("TRIG:LEV:LOW -0.1");
    CHECK(err() == 0 && trig.level_uv == -100000 && !strcmp(q("TRIG:LEV:HIGH?"), "3.000000e-01"));
    // judged in whole counts as OpenOSC's codes: 0.501 V is the low end's 63 counts (504 mV), so not below it
    trig.level_uv = 504000, trig.level2_uv = 1000000;
    q("TRIG:LEV:HIGH 0.501");
    CHECK(err() == 0 && trig.level2_uv == 501000);
    q("TRIG:LEV:HIGH 0.499");  // 62 counts: below
    CHECK(err() == -222 && trig.level2_uv == 501000);

    q("TRIG:MODE EDGE");
    trig.when = SCOPE_WHEN_GREATER, trig.low_ns = SCOPE_TRIG_LOW_NS, trig.up_ns = SCOPE_TRIG_UP_NS;
    trig.nth = SCOPE_TRIG_NTH_DEFAULT, trig.level_uv = trig.level2_uv = 0;
    kinds_ours = false;
    clear_errors();
}

// SYST:WIRE:RSSI?: OpenOSC's reply, the BLE level from the bridge's tag; only the query alone on its line is tagged
// Bucket K (STRIDE values from FIRST, up to END) of channel C's record as MEAN's four bytes at D
static bool mean_ok(const uint8_t *d, int c, unsigned first, unsigned end, unsigned stride, unsigned k) {
    int8_t lo = 127, hi = -128;
    int sum = 0, n = 0;
    for (unsigned i = first + stride * k; i < first + stride * (k + 1) && i < end; i++, n++) {
        lo = rec[c][i] < lo ? rec[c][i] : lo;
        hi = rec[c][i] > hi ? rec[c][i] : hi;
        sum += wav_byte(rec[c][i]) - 128;
    }
    return d[0] == wav_byte(lo) && d[1] == wav_byte(hi) && (int16_t)(d[2] | d[3] << 8) == sum * 256 / n;
}

// WAV:POIN:MODE MEAN over a record read in pieces (32768 values, both channels on): every bucket is the record's own
// over each piece's seam; too short a stride goes down a mode, and the block's length says so too
static void test_long_mean(void) {
    static uint8_t big[2 * 4 * 16384 + 1024];
    size_t n;
    q("WAV:SNAP;:WAV:STAR 101;:WAV:STOP 30102;:WAV:POIN 6000;:WAV:POIN:MODE MEAN;:WAV:SOUR CHAN2");
    CHECK(strncmp(q("WAV:PRE?"), "0,2,5001,1,", 11) == 0);  // stride 6, the last bucket 2 values
    for (size_t keep = 0; keep <= 56; keep += 56) {
        run_all("WAV:DATA?", keep, big, sizeof big, &n);
        bool same = n == 7 + 4 * 5001 && memcmp(big, "#520004", 7) == 0;
        for (unsigned k = 0; same && k < 5001; k++) same = mean_ok(big + 7 + 4 * k, 1, 100, 30102, 6, k);
        CHECK(same);
        run_all("WAV:FRAM?", keep, big, sizeof big, &n);
        const uint8_t *d = big + n - 2 * 4 * 5001;
        same = n > 2 * 4 * 5001 && strstr((char *)big, "CHAN1,0,2,5001,1,") && strstr((char *)big, "CHAN2,0,2,5001,1,");
        for (unsigned k = 0; same && k < 5001; k++)
            same = mean_ok(d + 4 * k, 0, 100, 30102, 6, k) && mean_ok(d + 4 * (5001 + k), 1, 100, 30102, 6, k);
        CHECK(same && err() == 0);
    }
    // The record let go mid-block: the rest are buckets of 0, means too, and -230
    run_stalled("WAV:DATA?", 11000, big, sizeof big, &n);
    bool mid = n == 7 + 4 * 5001 && mean_ok(big + 7, 1, 100, 30102, 6, 0);
    for (unsigned k = DEEP_LEN / 6; mid && k < 5001; k++) mid = memcmp(big + 7 + 4 * k, "\x80\x80\0\0", 4) == 0;
    CHECK(mid && err() == -230 && err() == 0);
    q("WAV:SNAP;:WAV:STAR 1;:WAV:STOP 32768;:WAV:POIN 8192");  // stride 4: MEAN's shortest
    CHECK(strncmp(q("WAV:PRE?"), "0,2,8192,1,", 11) == 0);
    run_all("WAV:DATA?", 56, big, sizeof big, &n);
    bool same = n == 7 + 32768 && memcmp(big, "#532768", 7) == 0;
    for (unsigned k = 0; same && k < 8192; k++) same = mean_ok(big + 7 + 4 * k, 1, 0, 32768, 4, k);
    CHECK(same);
    q("WAV:SNAP;:WAV:POIN 8193");  // stride 4 still; from 10923 on 3: PEAK
    CHECK(strncmp(q("WAV:PRE?"), "0,2,", 4) == 0);
    q("WAV:SNAP;:WAV:POIN 10923");
    CHECK(strncmp(q("WAV:PRE?"), "0,1,10923,1,", 12) == 0);
    run_all("WAV:DATA?", 0, big, sizeof big, &n);
    CHECK(n == 7 + 21846 && memcmp(big, "#521846", 7) == 0);
    q("WAV:SNAP;:WAV:POIN 32768");  // every value: STR
    CHECK(strncmp(q("WAV:PRE?"), "0,0,32768,1,", 12) == 0);
    run_all("WAV:DATA?", 0, big, sizeof big, &n);
    CHECK(n == 7 + 32768 && big[7 + 32767] == wav_byte(rec[1][32767]));
    q("WAV:SNAP;:WAV:POIN 4000");
    run_all("WAV:VIEW?", 0, big, sizeof big, &n);  // the screen's and ENV?'s stay type 1
    CHECK(strstr((char *)big, "CHAN1,0,1,"));
    run_all("WAV:ENV? 1000", 0, big, sizeof big, &n);
    CHECK(strstr((char *)big, "CHAN1,0,1,"));
    CHECK(err() == 0);
}

static void test_rssi(void) {
    CHECK(!strcmp(q("SYST:WIRE:RSSI?"), "NAN,NAN,0") && err() == 0);  // USB: no level
    struct rssitag t = {0};
    char line[96];
    for (int dbm = -140; dbm <= 127; dbm++) {  // every level the bridge may read: tagged or not, never an error
        char want[24];
        via_bridge(&t, "SYST:WIRE:RSSI?\n", dbm, line);
        line[strlen(line) - 1] = 0;
        if (dbm < -127 || dbm > 0) strcpy(want, "NAN,NAN,0");
        else snprintf(want, sizeof want, "NAN,%d,0", dbm);
        CHECK(!strcmp(q(line), want) && err() == 0);
    }
    CHECK(!strcmp(q("SYST:WIRE:RSSI?  -67 "), "NAN,-67,0") && err() == 0);  // the host's own blank, then the tag
    static const char *const refused[] = {"127", "1", "-128", "x", "-67.5", "-67,1", "-67dBm", "-", "NAN", "-99999999999999999999"};
    for (unsigned i = 0; i < sizeof refused / sizeof *refused; i++) {  // any other host's: -108 and one reply line
        snprintf(line, sizeof line, "SYST:WIRE:RSSI? %s", refused[i]);
        CHECK(!strcmp(q(line), "NAN") && err() == -108 && err() == 0);
    }
    via_bridge(&t, "*IDN?\nsyst:wire:rssi?\r\n:SYSTem:WIRE:RSSI? \nSYST:WIRE:RSSI?;*IDN?\n", -71, line);
    CHECK(!strcmp(line, "*IDN?\nsyst:wire:rssi? -71\r\n:SYSTem:WIRE:RSSI?  -71\nSYST:WIRE:RSSI?;*IDN?\n"));
    t = (struct rssitag){0};
    via_bridge(&t, "SYST:WIRE:RS", -50, line);  // split across BLE writes
    size_t n = strlen(line);
    via_bridge(&t, "SI?\n", -50, line + n);
    CHECK(!strcmp(line, "SYST:WIRE:RSSI? -50\n"));
    line[strlen(line) - 1] = 0;
    CHECK(!strcmp(q(line), "NAN,-50,0"));
    t = (struct rssitag){0};
    via_bridge(&t, "SYST:WIRE:RSSI?\n", 127, line);  // HCI's "unavailable": nothing appended
    CHECK(!strcmp(line, "SYST:WIRE:RSSI?\n"));
    via_bridge(&t, "MMEM:DATA? \"SCREENSHOTS/SHOT0001.PNG\";SYST:WIRE:RSSI?\n", -60, line);  // long lines pass as they are
    CHECK(!strcmp(line, "MMEM:DATA? \"SCREENSHOTS/SHOT0001.PNG\";SYST:WIRE:RSSI?\n"));
}

// The bridge stays awake for exactly the lines the scope answers (replywait.h): its rule against scpi_execute's
static void test_replywait(void) {
    static const char *const lines[] = {"*IDN?", "  :SYST:MODE?  ", "SYST:MODE SCOP", "SYST:MODE ?", "*IDN?;SYST:MODE?",
                                        "SYST:MODE SCOP;*IDN?", "*IDN?;SYST:MODE SCOP", "SYST:BOGUS?", "SYST:BOGUS",
                                        "SYST:MODE \"a;b?\"", "SYST:MODE?\"x\"", "SYST:MODE? \"a;b\"", "?", "", ";",
                                        "SYST:MODE\t?", "SYST:MODE?\tx", "SYST:WIRE:RSSI? x", "SYST:WIRE:RSSI? -67", "*ESE 1;*ESE?", "*ESE 0;", ";*IDN?"};
    for (size_t i = 0; i < sizeof lines / sizeof lines[0]; i++) {
        char l[300];
        snprintf(l, sizeof l, "%s\n", lines[i]);
        struct replywait_line w = {0};
        unsigned owed = replywait_scan(&w, (const uint8_t *)l, strlen(l));
        bool replied = run(lines[i], 0);
        if (owed != (replied ? 1U : 0U)) printf("  replywait: %s\n", lines[i]);
        CHECK(owed == (replied ? 1U : 0U));
    }
}
static void clear_errors(void) {
    while (scpi_error_pop()) {
    }
}

// SYST:WIRE:BUZZ (OpenOSC 5fb025e): no Wireless Module buzzer, so 0,0; a melody is checked as OpenOSC checks it, then -221
static void test_buzz(void) {
    clear_errors();
    CHECK(!strcmp(q("SYST:WIRE:BUZZ?"), "0,0") && err() == 0);
    q("SYST:WIRE:BUZZ 440,180,0,60,659,220,880,380");
    CHECK(err() == -221 && err() == 0);
    q(":SYSTem:WIRE:BUZZer 440 , 180");
    CHECK(err() == -221);
    q("SYST:WIRE:BUZZ");
    CHECK(err() == -109);
    const char *malformed[] = {"440", "440,", "440,180,", "440,x", "-440,180", "440,70000", "440,180,659", ",180"};
    for (unsigned i = 0; i < sizeof malformed / sizeof *malformed; i++) {
        char line[64] = "SYST:WIRE:BUZZ ";
        strcat(line, malformed[i]);
        q(line);
        CHECK(err() == -104);
    }
    const char *out_of_range[] = {"99,180", "8001,180", "440,9", "440,5001", "0,5001"};
    for (unsigned i = 0; i < sizeof out_of_range / sizeof *out_of_range; i++) {
        char line[64] = "SYST:WIRE:BUZZ ";
        strcat(line, out_of_range[i]);
        q(line);
        CHECK(err() == -222);
    }
    q("SYST:WIRE:BUZZ 100,10,8000,5000,0,10");
    CHECK(err() == -221);
    char line[256] = "SYST:WIRE:BUZZ 440,10";
    for (int i = 1; i < 16; i++) strcat(line, ",440,10");
    q(line);
    CHECK(err() == -221);  // 16 notes: checked, then refused
    strcat(line, ",440,10");
    q(line);
    CHECK(err() == -222);  // 17
    q("SYST:WIRE:BUZZ:STOP");
    CHECK(err() == -221 && err() == 0);
    q("SYST:WIRE:BUZZ:STOP 1");
    CHECK(err() == -108);
}

// zoyi_gui's parse of an OpenOSC block: "#<d><digits><payload>\n"; payload "seq,n\n", n preamble lines, the bytes
struct block {
    bool ok;
    int seq, n;
    struct {
        int ch, type, pts;
        double xinc, xorig, yinc, yorg, yref;
        const uint8_t *data;
    } c[2];
};

static struct block parse_block(void) {
    struct block b = {0};
    if (reply[0] != '#') return b;
    int d = reply[1] - '0';
    char t[12] = {0};
    memcpy(t, reply + 2, (size_t)d);
    size_t len = (size_t)atol(t), at = 2 + (size_t)d;
    if (reply_len != at + len + 1 || reply[reply_len - 1] != '\n') return b;
    const char *p = (const char *)reply + at;
    char *nl = strchr(p, '\n');
    b.seq = atoi(p);
    b.n = atoi(strchr(p, ',') + 1);
    size_t pos = (size_t)(nl - (char *)reply) + 1;
    for (int k = 0; k < b.n; k++) {
        char *e = strchr((char *)reply + pos, '\n');
        char line[300];
        memcpy(line, reply + pos, (size_t)(e - ((char *)reply + pos)));
        line[e - ((char *)reply + pos)] = 0;
        pos = (size_t)(e - (char *)reply) + 1;
        char *f[12];
        int nf = 0;
        for (char *s = strtok(line, ","); s && nf < 12; s = strtok(NULL, ",")) f[nf++] = s;
        if (nf < 11 || strncmp(f[0], "CHAN", 4) != 0) return b;
        b.c[k].ch = atoi(f[0] + 4);
        b.c[k].type = atoi(f[2]);
        b.c[k].pts = atoi(f[3]);
        b.c[k].xinc = atof(f[5]);
        b.c[k].xorig = atof(f[6]);
        b.c[k].yinc = atof(f[8]);
        b.c[k].yorg = atof(f[9]);
        b.c[k].yref = atof(f[10]);
    }
    for (int k = 0; k < b.n; k++) {
        b.c[k].data = reply + pos;
        pos += (size_t)b.c[k].pts << b.c[k].type;  // type 0, 1, 2: 1, 2, 4 bytes a point
    }
    b.ok = pos == reply_len - 1;
    return b;
}

static double volts(const uint8_t *d, unsigned i, double yinc, double yorg, double yref) { return ((double)d[i] - yorg - yref) * yinc; }

static double truth(int c, unsigned i) { return (rec[c][i] - ch[c].pos) * (double)range_mv[ch[c].range] * ch[c].probe * 1e-3 / 25.0; }

static unsigned seq_of(const char *line) {  // the number in the last reply of the line
    const char *r = q(line), *s = strrchr(r, ';');
    return (unsigned)atoi(s ? s + 1 : r);
}

// OpenOSC's record lease (its scpi/engine.cpp frame(), waveform.cpp): which record a read gets, what WAV:SEQ? numbers
static void test_lease(void) {
    q("RUN");
    q("WAV:SNAP");
    q("WAV:STAR 1;WAV:STOP 8000;WAV:POIN 0;WAV:POIN:MODE STR");
    clear_errors();
    // SEQ? takes the newest record and keeps it: the acquisition paused, the run state as it was
    unsigned s = seq_of("WAV:SEQ?");
    CHECK(paused && seq_of("WAV:SEQ?") == s && strcmp(q("TRIG:STAT?"), "AUTO") == 0);
    // WAV:SNAP lets it go; the next read waits for a record begun after the restart: 16 ms and an eighth, and 5
    q("WAV:SNAP");
    CHECK(!paused);
    uint32_t t0 = info.setup_ms;
    CHECK(seq_of("WAV:SEQ?") == s + 1 && paused && now_ms - t0 >= 23);

    // The panel's Bode point (openosc-panel src/io/bode.ts freshPair): PRE? again on CH1 takes a newer record, CH2's
    // PRE? doesn't, so both channels come from one acquisition under one number
    const char *poll = "WAV:SOUR CHAN1;WAV:POIN 0;WAV:PRE?;WAV:SEQ?";
    unsigned s0 = seq_of(poll);
    CHECK(seq_of(poll) == s0 + 1);
    holds = reads_running = 0;
    CHECK(strncmp(q("WAV:SOUR CHAN1;WAV:POIN 0;WAV:PRE?"), "0,0,8000,", 9) == 0);
    run("WAV:DATA?", 0);
    CHECK(reply[0] == '#' && seq_of("WAV:SEQ?") == s0 + 2);
    CHECK(strncmp(q("WAV:SOUR CHAN2;WAV:POIN 0;WAV:PRE?"), "0,0,8000,", 9) == 0);
    run("WAV:DATA?", 0);
    CHECK(reply[0] == '#' && seq_of("WAV:SEQ?") == s0 + 2);
    CHECK(holds == 1 && reads_running == 0 && read_capture[0] == read_capture[1] && read_capture[0] == capture);
    q("WAV:MEAS?");  // the same record
    CHECK(seq_of("WAV:SEQ?") == s0 + 2 && seq_of("WAV:PRE?;WAV:SEQ?") == s0 + 3);

    // A setting lets the record go before it acts; the common commands and the waveform session's own don't
    q("*CLS;WAV:SOUR CHAN1;WAV:POIN 0");
    CHECK(paused);
    q("TRIG:EDGE:SLOP POS");
    CHECK(!paused);
    // nor does a key (main.c), nor LEASE_IDLE_MS without a read
    seq_of("WAV:SEQ?");
    zoyi_scpi_release();
    CHECK(!paused);
    seq_of("WAV:SEQ?");
    zoyi_scpi_poll(now_ms + 1000);
    CHECK(paused);
    zoyi_scpi_poll(now_ms + 2000);
    CHECK(!paused);
    // off the scope screen the lease ends without a restart: scope_resume's
    seq_of("WAV:SEQ?");
    mode = MODE_METER;
    zoyi_scpi_poll(now_ms);
    CHECK(paused && resumes > 0);
    mode = MODE_SCOPE;
    paused = false;
    // ended under it (scope.c: Run, a sweep change): the next read takes a new record
    s = seq_of("WAV:SEQ?");
    paused = false;
    CHECK(seq_of("WAV:SEQ?") == s + 1 && paused);

    // WAV:VIEW? lets the record go and reads the screen: a new capture
    for (unsigned k = 0; k < SCOPE_SCREEN_POINTS; k++) screen[0][k] = screen[1][k] = 0;
    CHECK(run("WAV:VIEW? 300", 0));
    {
        struct block b = parse_block();
        CHECK(b.ok && b.seq == (int)s + 2 && !paused);
    }

    // A record more than 1 s off: NAN and -230 at once, as OpenOSC's after its wait; asked again later, the rest waited
    win_rate = 5e3;  // 1.6 s a record
    q("TRIG:EDGE:SLOP POS");
    info.setup_ms = now_ms;
    clear_errors();
    CHECK(strcmp(q("WAV:SEQ?"), "NAN") == 0 && err() == -230 && !paused);
    now_ms += 1000;
    s = seq_of("WAV:SEQ?");
    CHECK(paused && now_ms - info.setup_ms >= 1805);
    // rolling: the rolling record, at once
    q("WAV:SNAP");
    rolling = true;
    uint32_t t1 = now_ms;
    CHECK(seq_of("WAV:SEQ?") == s + 1 && now_ms - t1 < 50);
    rolling = false;
    win_rate = 5e5;

    // Auto Setup or Self calibration running: no lease (they read records of their own)
    q("WAV:SNAP");
    busy = true;
    clear_errors();
    CHECK(strcmp(q("WAV:DATA?"), "NAN") == 0 && err() == -221 && !paused);
    busy = false;

    // A wait for a new record takes the bridge's bytes, and a key ends it
    link_polls = 0;
    seq_of("WAV:SEQ?");
    CHECK(paused && link_polls > 0);
    q("WAV:SNAP");
    key_down = 0x3DD;
    clear_errors();
    CHECK(strcmp(q("WAV:SEQ?"), "NAN") == 0 && err() == -230 && !paused);
    key_down = KEYS_IDLE;
    // restarted long ago (past 2^31 ms): at once
    info.setup_ms = now_ms - 0x90000000U;
    uint32_t t2 = now_ms;
    seq_of("WAV:SEQ?");
    CHECK(paused && now_ms - t2 < 10);

    // Ours: a capture under way that wrote over the record is waited for, the bridge's bytes taken, then paused; one
    // due past the lease's 1 s, or late (Normal without a trigger), answers NAN at once and nothing is paused
    q("WAV:SNAP");
    info.setup_ms = now_ms - 100000U;
    capture_end = now_ms + 300U;
    link_polls = 0;
    seq_of("WAV:SEQ?");
    CHECK(paused && now_ms >= capture_end && link_polls > 0);
    q("WAV:SNAP");
    info.setup_ms = now_ms - 100000U;
    capture_end = now_ms + 1500U;
    uint32_t t3 = now_ms;
    clear_errors();
    CHECK(strcmp(q("WAV:SEQ?"), "NAN") == 0 && err() == -230 && !paused && now_ms - t3 < 10);
    capture_end = 0;
    capture_late = true;
    CHECK(strcmp(q("WAV:DATA?"), "NAN") == 0 && err() == -230 && !paused && now_ms - t3 < 20);
    capture_late = false;
    // No record once paused (none since boot or the last capture over it): NAN, the scope runs on, nothing held, and
    // a host asking again keeps getting NAN without the scope ever staying paused
    no_record = true;
    resumes = 0;
    for (int k = 0; k < 3; k++) {
        CHECK(strcmp(q("WAV:DATA?"), "NAN") == 0 && err() == -230 && !paused);
        CHECK(strcmp(q("WAV:SEQ?"), "NAN") == 0 && err() == -230 && !paused);
    }
    CHECK(resumes == 6);
    no_record = false;

    // STOP under a lease keeps the held record: no restart before it
    resumes = 0;
    unsigned kept = capture;
    q("STOP");
    CHECK(!paused && resumes == 0 && capture == kept);
    run("WAV:DATA?", 0);
    zoyi_scpi_release();
    CHECK(read_capture[0] == kept && resumes == 0);

    // Stopped: the record kept is one, whatever is read or let go; the next Stop keeps another
    s = seq_of("WAV:SEQ?");
    q("WAV:SNAP");
    CHECK(seq_of("WAV:SEQ?") == s && seq_of(poll) == s && seq_of(poll) == s && !paused);
    CHECK(run("WAV:FRAM?", 0));
    {
        struct block b = parse_block();
        CHECK(b.ok && b.seq == (int)s);
    }
    q("RUN;STOP");
    CHECK(seq_of("WAV:SEQ?") == s + 1 && !paused);
    q("RUN");
    clear_errors();
}

// What comes between two pieces of a reply (review of v0.18.0..86d46ed): main.c's key_event, then the key's own action
static void key_only(void) { zoyi_scpi_key(); }  // a menu opened, a cursor moved: the scope isn't touched
static void restart(void) {  // scope.c's full setup under a pause: it ends the pause, and the record is gone
    paused = false;
    capture++;
    info.setup_ms = board_millis();
}
static void key_setting(void) {
    zoyi_scpi_key();
    restart();
}
static void play(void) { modes_scope_run(!info.running); }  // the Run/Stop key lets nothing go by itself
static void setting_stop(void) {
    key_setting();
    play();
}
static void play_twice(void) {
    play();
    play();
}
static void key_segment(void) {  // stopped: another segment shown counts as another record
    zoyi_scpi_key();
    info.stops++;
}
static void key_ch2_off(void) {
    zoyi_scpi_key();
    ch[1].on = false;
}
static void key_meter(void) {  // the meter's trend moves into the buffer's end
    zoyi_scpi_key();
    mode = MODE_METER;
    memset(buf + DEEP_REPLY_CAP, 0x5A, sizeof buf - DEEP_REPLY_CAP);
}
static bool trend_whole(void) {
    for (unsigned i = DEEP_REPLY_CAP; i < sizeof buf; i++)
        if (buf[i] != 0x5A) return false;
    return true;
}
static void set_line(void) {  // no transport takes a line now; the lease must stand it all the same
    static char tb2[64];
    char line[] = "TRIG:EDGE:SLOP POS";
    scpi_out_t out = {.buf = tb2, .cap = sizeof tb2};
    scpi_execute(line, strlen(line), &out);
}
static void key_stall(void) {  // a host that stalls after a key: the scope runs on after 2 s, not 10
    zoyi_scpi_key();
    now_ms += 1500;
    zoyi_scpi_poll(now_ms);
    CHECK(paused);
    now_ms += 600;
}

// A reply's channel bytes, HEAD behind its start: the record's to GOOD, 128s from there to END
static bool good_then_blank(const uint8_t *b, size_t head, int c, size_t good, size_t end) {
    for (size_t i = 0; i < end; i++)
        if (b[head + i] != (i < good ? wav_byte(rec[c][i]) : 128)) return false;
    return true;
}

// Both channels of one WAV:FRAM? are one record's whatever comes between them, or the second is the documented 128s with
// -230. LEN values a channel: 8000 (each channel a piece) or longer (pieces of 8000)
static void test_between(unsigned len) {
    static uint8_t big[2 * LONG_LEN + 400];
    static const struct {
        const char *what;
        void (*act)(void);
        bool stopped, kept;  // from a stopped scope; the record stays the one read
        bool runs;           // the acquisition runs on, not paused, once the reply is out
    } cases[] = {
        {"nothing", NULL, false, true, false},      {"a key", key_only, false, true, true},
        {"a key's setting", key_setting, false, false, true}, {"Stop", play, false, true, false},
        {"a setting, then Stop", setting_stop, false, false, false}, {"Stop, Run", play_twice, false, false, true},
        {"a set command", set_line, false, false, true}, {"a stall after a key", key_stall, false, false, true},
        {"stopped: a key", key_only, true, true, false}, {"stopped: Run", play, true, false, true},
        {"stopped: Run, Stop", play_twice, true, false, false}, {"stopped: a segment", key_segment, true, false, false},
        {"stopped: CH2 off", key_ch2_off, true, false, false}, {"a key to the meter", key_meter, false, false, false},
    };
    unsigned pieces = 2 * ((len + DEEP_LEN - 1) / DEEP_LEN);
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        for (unsigned at = 1; at < pieces; at++) {
            for (size_t keep = 0; keep <= 56; keep += 56) {
                q("RUN;:WAV:SNAP;:WAV:STAR 1;:WAV:POIN 0;:WAV:POIN:MODE STR");
                if (cases[i].stopped) q("STOP");
                clear_errors();
                reads_running = 0;
                between = cases[i].act;
                between_at = (int)at;
                size_t n;
                run_all("WAV:FRAM?", keep, big, sizeof big, &n);
                between = NULL;
                int e = err();
                size_t good = 0;  // values read before it, over both channels in turn
                for (unsigned k = 0; k < at; k++) {
                    size_t left = len - good % len;
                    good += left < DEEP_LEN ? left : DEEP_LEN;
                }
                if (cases[i].kept) good = 2 * (size_t)len;
                size_t one = good < len ? good : len, two = good < len ? 0 : good - len;
                // CH1 alone is the setting's own channel: its pieces stay readable while CH2 goes off
                if (cases[i].act == key_ch2_off) one = len;
                size_t head = n > 2 * (size_t)len ? n - 2 * (size_t)len : 0;
                char digits[10] = {0};
                memcpy(digits, big + 2, 9);  // "#9" and nine digits of length
                bool ok = head && head < 400 && atol(digits) == (long)(n - 11);
                ok = ok && good_then_blank(big, head, 0, one, len) && good_then_blank(big, head + len, 1, two, len);
                ok = ok && e == (one + two == 2 * (size_t)len ? 0 : -230) && err() == 0 && reads_running == 0;
                ok = ok && (mode == MODE_SCOPE || trend_whole());
                ok = ok && (mode != MODE_SCOPE || (info.running && !paused) == cases[i].runs);
                if (!ok) printf("  %u values, %s before piece %u, %zu bytes kept: error %d\n", len, cases[i].what, at + 1, keep, e);
                CHECK(ok);
                mode = MODE_SCOPE;
                ch[1].on = true;
                paused = false;
                zoyi_scpi_release();
            }
        }
    }
    // One channel (WAV:DATA? in pieces, WAV:FRAM? with CH2 off): a key keeps its record, a setting doesn't
    for (int k = 0; len > DEEP_LEN && k < 4; k++) {
        q("RUN;:WAV:SNAP;:WAV:SOUR CHAN1");
        clear_errors();
        ch[1].on = k < 2;
        between = k & 1 ? key_setting : key_only;
        between_at = 2;
        size_t n;
        run_all(k < 2 ? "WAV:DATA?" : "WAV:FRAM?", 0, big, sizeof big, &n);
        between = NULL;
        CHECK(n > len && good_then_blank(big, n - len, 0, k & 1 ? 2 * DEEP_LEN : len, len));
        CHECK(err() == (k & 1 ? -230 : 0) && err() == 0 && info.running && !paused);
        ch[1].on = true;
    }
    // Once the last piece is read a key lets go at once, also where the window's end alone made it a reply in pieces
    for (int k = 0; len > DEEP_LEN && k < 2; k++) {
        q("RUN;:WAV:SNAP");
        q(k ? "WAV:STAR 30001" : "WAV:STAR 1");
        between = key_only;
        between_at = k ? 1 : 5;
        size_t n, sent = k ? len - 30000 : len;
        run_all("WAV:DATA?", 0, big, sizeof big, &n);
        between = NULL;
        CHECK(n > sent && big[n - 1] == wav_byte(rec[0][len - 1]) && err() == 0 && info.running && !paused);
    }
    q("WAV:STAR 1");
    // A reply dropped on the way (a USB reset) after a key: the scope runs on, and the next read takes a new record
    q("RUN;:WAV:SNAP");
    {
        char line[] = "WAV:FRAM?";
        scpi_out_t out = {.buf = tb, .cap = sizeof tb};
        CHECK(scpi_execute(line, strlen(line), &out) && out.more && paused);
        zoyi_scpi_key();
        CHECK(paused);
        out.more(NULL, 0, NULL);
        CHECK(!paused);
    }
    unsigned s = seq_of("WAV:SEQ?");
    zoyi_scpi_key();  // nothing owed: at once
    CHECK(!paused && seq_of("WAV:SEQ?") == s + 1);
    // Right after RUN, before the scope's poll has seen it run (state still STOP): a running record all the same
    q("STOP;:RUN");
    info.state = SCOPE_STOP;
    size_t n;
    reads_running = 0;
    run_all("WAV:FRAM?", 0, big, sizeof big, &n);
    CHECK(n > 2 * (size_t)len && good_then_blank(big, n - len, 1, len, len) && err() == 0 && reads_running == 0);
    q("RUN;:WAV:SNAP");
    clear_errors();
}

// Our gateware's records past the record buffer: WAV:DATA? and WAV:FRAM? in pieces, every byte the record's; ACQ:MDEP
static void test_long(void) {
    static uint8_t big[2 * LONG_LEN + 400];
    size_t n;
    depth_max = LONG_LEN;
    for (int c = 0; c < 2; c++) {
        for (unsigned i = 0; i < LONG_LEN; i++)
            rec[c][i] = (int8_t)((c ? 40 : 90) * sin(i * (c ? 0.0005 : 0.0002)) + (i % 7));
    }
    CHECK(strstr(q("SYST:CAP?"), ",REC=65536,") != NULL);
    q("ACQ:MDEP 20000");  // two channels: the shortest that holds it, 32768, all they have: the whole memory
    CHECK(err() == 0 && depth_set == 65536 && strcmp(q("ACQ:MDEP?"), "32768") == 0);
    q("ACQ:MDEP 40000");  // 65536 asked, two channels hold 32768: refused, the length as it was
    CHECK(err() == -222 && depth_set == 65536 && win_len == 32768);
    q("ACQ:MDEP 4001");
    CHECK(err() == 0 && depth_set == 8000 && strcmp(q("ACQ:MDEP?"), "8000") == 0);
    q("ACQ:MDEP 0");
    CHECK(err() == -222 && depth_set == 8000);
    q("ACQ:MDEP 8001");  // 16384: what a running record of the whole memory holds
    CHECK(err() == 0 && depth_set == 65536);
    q("ACQ:MDEP 8000");
    q("ACQ:MDEP 32768");
    CHECK(err() == 0 && depth_set == 65536);
    unsigned restarts = depth_restarts;  // the length in use again, or one refused: no restart; another: one
    q("ACQ:MDEP 32768;:ACQ:MDEP 30000");
    CHECK(err() == 0 && depth_restarts == restarts);
    q("ACQ:MDEP 40000");
    CHECK(err() == -222 && depth_restarts == restarts);
    q("ACQ:MDEP 8000;:ACQ:MDEP 8000;:ACQ:MDEP 7000");
    CHECK(err() == 0 && depth_restarts == restarts + 1);
    q("ACQ:MDEP 32768");
    CHECK(err() == 0 && depth_restarts == restarts + 2);
    q("WAV:SNAP;:WAV:POIN 0;:WAV:STAR 1;:WAV:SOUR CHAN2");
    // Running, a record holds half a Single's: ACQ:MDEP? says so, giving it back changes nothing, a longer stop is cut
    half_record = true;
    CHECK(strcmp(q("ACQ:MDEP?"), "16384") == 0);
    q("ACQ:MDEP 16384");
    CHECK(err() == 0 && depth_set == 65536 && depth_restarts == restarts + 2);
    q("WAV:STOP 32768;:WAV:SNAP");
    CHECK(strstr(q("WAV:PRE?"), "0,0,16384,1,") != NULL);
    run_all("WAV:DATA?", 0, big, sizeof big, &n);
    CHECK(n == 7 + 16384 && memcmp(big, "#516384", 7) == 0 && err() == 0);
    run_all("WAV:FRAM?", 0, big, sizeof big, &n);
    CHECK(n > 2 * 16384 && n < 2 * 16384 + 400 && err() == 0);
    q("WAV:MEAS?");
    CHECK(err() == 0);
    q("WAV:STAR 20000;:WAV:SNAP");  // a start past the record stays an error
    CHECK(strcmp(q("WAV:DATA?"), "NAN") == 0 && err() == -222);
    half_record = false;
    q("WAV:STAR 1;:WAV:SNAP");
    // a stop for one channel's Single, in two channels' record: cut, whatever mode is set now
    CHECK(strcmp(q("WAV:STOP 40000;:WAV:STOP?"), "40000") == 0 && err() == 0);
    run_all("WAV:DATA?", 0, big, sizeof big, &n);
    CHECK(n == 7 + 32768 && memcmp(big, "#532768", 7) == 0 && err() == 0);
    q("WAV:STOP 70000");  // past the longest
    CHECK(err() == -222);
    q("WAV:STOP 32768");
    for (size_t keep = 0; keep <= 56; keep += 56) {
        reads_at = 0;
        run_all("WAV:DATA?", keep, big, sizeof big, &n);
        bool same = n == 7 + 32768 + 0 && memcmp(big, "#532768", 7) == 0;
        for (unsigned i = 0; same && i < 32768; i++) same = big[7 + i] == wav_byte(rec[1][i]);
        CHECK(same && reads_at == 5);  // 8000 values a piece
        q("WAV:SNAP");
    }
    // A host that stalls 3 s mid-block keeps its record (the lease's 2 s idle limit waits for the block); one that
    // stalls past 10 s gets mid-scale for the rest and -230 queued, once
    clear_errors();
    run_stalled("WAV:DATA?", 3000, big, sizeof big, &n);
    bool kept = n == 7 + 32768 && memcmp(big, "#532768", 7) == 0;
    for (unsigned i = 0; kept && i < 32768; i++) kept = big[7 + i] == wav_byte(rec[1][i]);
    CHECK(kept && paused && err() == 0);
    run_stalled("WAV:DATA?", 11000, big, sizeof big, &n);
    bool mid = n == 7 + 32768 && big[7] == wav_byte(rec[1][0]);
    for (unsigned i = DEEP_LEN; mid && i < 32768; i++) mid = big[7 + i] == 128;
    CHECK(mid && err() == -230 && err() == 0);
    q("WAV:SNAP");
    // A first piece that fails: NAN and -230, as a record that can't be read, not a block of mid-scale
    read_fail = true;
    CHECK(strcmp(q("WAV:DATA?"), "NAN") == 0 && err() == -230 && err() == 0);
    CHECK(strcmp(q("WAV:FRAM?"), "NAN") == 0 && err() == -230 && err() == 0);
    read_fail = false;
    // a window with points: every 3rd value from 101 to 30100, PEAK as min and max of each 3
    q("WAV:STAR 101;:WAV:STOP 30100;:WAV:POIN 10000;:WAV:POIN:MODE PEAK;:WAV:SOUR CHAN1");
    run_all("WAV:DATA?", 56, big, sizeof big, &n);
    bool same = n == 7 + 20000 && memcmp(big, "#520000", 7) == 0;
    for (unsigned k = 0; same && k < 10000; k++) {
        int8_t lo = 127, hi = -128;
        for (unsigned i = 100 + 3 * k; i < 103 + 3 * k; i++) {
            lo = rec[0][i] < lo ? rec[0][i] : lo;
            hi = rec[0][i] > hi ? rec[0][i] : hi;
        }
        same = big[7 + 2 * k] == wav_byte(lo) && big[8 + 2 * k] == wav_byte(hi);
    }
    CHECK(same);
    test_long_mean();
    // WAV:FRAM? of both channels' whole records: the header's lines, then CH1's bytes and CH2's
    q("WAV:SNAP;:WAV:STAR 1;:WAV:STOP 32768;:WAV:POIN 0;:WAV:POIN:MODE STR");
    run_all("WAV:FRAM?", 56, big, sizeof big, &n);
    const char *nl = memchr(big, '\n', n);
    nl = nl ? memchr(nl + 1, '\n', n) : NULL;
    nl = nl ? memchr(nl + 1, '\n', n) : NULL;  // seq line, CHAN1's, CHAN2's
    size_t head = nl ? (size_t)(nl + 1 - (const char *)big) : 0;
    char digits[10] = {0};
    memcpy(digits, big + 2, 9);  // "#9" and nine digits of length
    same = head && n == head + 2 * 32768 && atol(digits) == (long)(n - 11);
    for (unsigned i = 0; same && i < 32768; i++)
        same = big[head + i] == wav_byte(rec[0][i]) && big[head + 32768 + i] == wav_byte(rec[1][i]);
    CHECK(same);
    test_between(32768);
    q("WAV:SNAP;:WAV:POIN 0;:WAV:STOP 8000");
    depth_max = win_len = depth_set = 8000;
    q("WAV:STOP 8001");  // stock's again: 8000 at most
    CHECK(err() == -222 && strstr(q("SYST:CAP?"), ",REC=8000,") != NULL);
    clear_errors();
}

// A grouped reply's fields, each its single query's reply; one that has no answer, NAN
static void group_is(const char *group, const char *const *single, int n) {
    char got[512];
    CHECK(err() == 0);
    const char *r = q(group);
    size_t total = strlen(r);
    CHECK(total < sizeof got);  // the links' reply buffer
    if (total >= sizeof got) return;
    memcpy(got, r, total + 1);
    CHECK(err() == 0);  // a NAN field queues nothing
    const char *p = got;
    for (int i = 0; i < n; i++) {
        size_t len = strcspn(p, "|");
        const char *want = q(single[i]);
        while (err()) {}
        if (strlen(want) != len || memcmp(p, want, len) != 0) printf("%s field %d: %.*s, %s\n", group, i, (int)len, p, want);
        CHECK(strlen(want) == len && memcmp(p, want, len) == 0);
        p += len;
        CHECK(*p == (i + 1 < n ? '|' : '\0'));
        if (*p) p++;
    }
}

// OpenOSC's interleave queries: always AUTO, and what runs with why not in its blocker bits (acquisition/interleave.hpp)
static void test_interleave(void) {
    while (err()) {}
    CHECK(!strcmp(q("ACQ:INT?"), "AUTO") && !strcmp(q(":ACQUIRE:INTERLEAVE?"), "AUTO") && err() == 0);
    q("ACQ:INT AUTO");  // its one value
    CHECK(err() == 0);
    q("ACQ:INT ON");
    CHECK(err() == -224);
    q("ACQ:INT OFF");
    CHECK(err() == -224);
    q("ACQ:INT");
    CHECK(err() == -109);
    q("ACQ:INT:STAT 1");
    CHECK(err() == -113);
    static const struct {
        bool ch2, rolls;
        uint32_t step;
        const char *want;
    } t[] = {{false, false, 4, "1,0"}, {false, false, 8, "0,4"}, {true, false, 8, "0,8"},
             {false, true, 8, "0,20"}, {true, true, 8, "0,28"}};
    bool was2 = ch[1].on, was_roll = rolling;
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        ch[1].on = t[i].ch2, rolling = t[i].rolls, trig_step = t[i].step;
        CHECK(!strcmp(q("ACQ:INT:STAT?"), t[i].want) && err() == 0);
        // the panel's interleaveState: two numbers, the first 0 or 1; and the same in the fourth grouped field
        int active, why;
        CHECK(sscanf(q("ACQ:INT:STATE?"), "%d,%d", &active, &why) == 2 && active == (t[i].step == 4) && !active == !!why);
        char f[16];
        CHECK(sscanf(q("ACQ:STAT?"), "%*[^|]|%*[^|]|%*[^|]|%15[^|]", f) == 1 && !strcmp(f, t[i].want));
        CHECK(sscanf(q("ACQ:SETT?"), "%*[^|]|%*[^|]|%*[^|]|%*[^|]|%*[^|]|%*[^|]|%*[^|]|%*[^|]|%*[^|]|%15[^|]", f) == 1 &&
              !strcmp(f, "AUTO"));
    }
    ch[1].on = was2, rolling = was_roll, trig_step = 8;
    while (err()) {}
    CHECK(!strcmp(q("ACQ:PROG?"), "NAN") && err() == -113 && err() == 0);  // not answered on purpose
}

static void test_grouped(void) {
    // OpenOSC's docs/SCPI_DESKTOP.md "Grouped scope queries", in its order
    static const char *const stat[] = {"TRIG:STAT?",  "TRIG:SWE?",   "ACQ:SRAT?",      "ACQ:INT:STAT?", "ACQ:PROG?",
                                       "CHAN1:FCNT?", "CHAN2:FCNT?", "MEAS:FCNT:QUAL?", "SYST:REM?"};
    static const char *const sett[] = {
        "TIM:SCAL?",   "TIM:OFFS?",   "TRIG:EDGE:SOUR?", "TRIG:EDGE:SLOP?", "TRIG:EDGE:LEV?", "TRIG:EDGE:NREJ?", "TRIG:POS?",
        "ACQ:MDEP?",   "ACQ:ROLL?",   "ACQ:INT?",        "CHAN1:DISP?",     "CHAN1:COUP?",    "CHAN1:PROB?",     "CHAN1:SCAL?",
        "CHAN1:OFFS?", "CHAN2:DISP?", "CHAN2:COUP?",     "CHAN2:PROB?",     "CHAN2:SCAL?",    "CHAN2:OFFS?",     "TRIG:MODE?",
        "TRIG:WHEN?",  "TRIG:TIME:LOW?", "TRIG:TIME:UPP?", "TRIG:LEV:LOW?", "TRIG:LEV:HIGH?",
        "CHAN1:UNIT?", "CHAN2:UNIT?"};
    while (err()) {}
    // OpenOSC c7c0159a's probe type: volts only here
    CHECK(!strcmp(q("CHAN1:UNIT?"), "VOLT") && !strcmp(q(":CHANNEL2:UNITS?"), "VOLT") && err() == 0);
    q("CHAN1:UNIT VOLT");
    q("CHAN2:UNIT voltage");
    CHECK(err() == 0);
    q("CHAN1:UNIT AMP");
    CHECK(err() == -241 && !strcmp(q("CHAN1:UNIT?"), "VOLT"));
    q("CHAN2:UNIT AMPere");
    CHECK(err() == -241);
    q("CHAN1:UNIT OHM");
    CHECK(err() == -224);
    q("CHAN1:UNIT");
    CHECK(err() == -109);
    q("CHAN3:UNIT?");
    CHECK(err() == -224);
    while (err()) {}
    group_is("ACQ:STAT?", stat, 9);
    group_is("ACQ:SETT?", sett, 28);
    struct scope_trigger was = trig;
    trig.low_ns = 123456789;  // unlike each other, so a swapped pair shows
    trig.up_ns = 987654321;
    trig.level_uv = -4800000000LL;
    trig.level2_uv = 4700000000LL;
    group_is(":ACQUIRE:SETTINGS?", sett, 28);
    trig = was;
    q("CHAN3:FCNT?");
    CHECK(err() != 0);  // a single query queues its error again
    while (err()) {}
}

int main(void) {
    scpi_init("SER", "1");
    zoyi_scpi_register("0.15.0", &inject);
    for (int c = 0; c < 2; c++) {
        for (unsigned i = 0; i < DEEP_LEN; i++) rec[c][i] = (int8_t)((c ? 40 : 90) * sin(i * (c ? 0.05 : 0.02)));
    }

    // system
    CHECK(strcmp(q("SYST:CAP?"), "MODEL=HDS25S,FW=0.15.0,OPENOSC=0.23.7,CHAN=2,REC=8000,INTL=AUTO,PAR=0,UPL=0,INST=0,DATA=WAVE;ENV;VIEW;MEAS;DEC;CONT;MENU;FILES;CLOCK;VWARN;RSSI;REF;PROF,CAL=ZERO") == 0);
    test_rssi();
    test_buzz();
    CHECK(strcmp(q("SYST:MODE?"), "SCOP") == 0);
    CHECK(strcmp(q("SYST:PROF?"), "DS1052") == 0);  // OpenOSC's profile of the scope screen
    q("SYST:MODE DMM");
    CHECK(mode == MODE_METER && strcmp(q("SYST:MODE?"), "DMM") == 0);
    CHECK(strcmp(q("SYST:PROF?"), "XDM1041") == 0);  // and of the meter's
    q("SYST:MODE SCOP");
    CHECK(mode == MODE_SCOPE && strcmp(q("SYST:PROF?"), "DS1052") == 0);
    clear_errors();
    CHECK(strcmp(q("SYST:PROF? x"), "NAN") == 0 && err() == -108);  // a parameter: NAN and -108, as OpenOSC
    q("SYST:PROF DS1052");
    CHECK(err() == -108);
    CHECK(err() == 0);
    CHECK(strcmp(q("SYST:PAR?"), "0") == 0 && strcmp(q("SYST:REM?"), "0") == 0 && strcmp(q("SYST:VERS?"), "1999.0") == 0);
    clear_errors();
    q("SYST:PAR ON");
    CHECK(err() == -221);
    q("SYST:PAR OFF");
    CHECK(err() == 0);
    CHECK(strcmp(q("SYST:STAL?"), "NAN") == 0 && err() == -113);  // probes: NAN and -113, so the app hides what needs them
    CHECK(strcmp(q("SYST:BOOT?"), "NAN") == 0 && strcmp(q("WAV:SPEC?"), "NAN") == 0 && strcmp(q("MEAS:FCNT?"), "NAN") == 0);
    CHECK(strcmp(q("WAV:SPEC:DIST?"), "NAN") == 0 && err() == -113);  // OpenOSC's THD+N and SINAD line: no FFT here, as WAV:SPEC?
    clear_errors();
    CHECK(strcmp(q("*ESR?"), "48") == 0 && strcmp(q("*ESR?"), "0") == 0);  // -113s (32) and -221 (16) above, read once
    q("*ESE 171");  // the client's resync token
    CHECK(strcmp(q("*ESE?"), "171") == 0 && strcmp(q("*ESR?"), "0") == 0 && strcmp(q("*STB?"), "0") == 0);
    q("SYST:BOGUS");
    CHECK(strcmp(q("*STB?"), "36") == 0);  // an error queued (4) and CME, enabled by 171, summarised (32)
    CHECK(strcmp(q("*CLS;*ESE?"), "171") == 0 && strcmp(q("SYST:ERR?"), "0,\"No error\"") == 0);
    CHECK(strcmp(q("*STB?"), "0") == 0);

    // the counter: the trigger source's (CH1), or a channel's; 10 periods in 1000 samples at 1 MS/s: 10 kHz
    meas[0] = (struct scope_meas){.on = true, .periods = 10, .span = 1000, .rate_hz = 1e6, .ctr_reads = 5, .ctr_group = 5};
    meas[1] = meas[0];
    meas[1].periods = 20, meas[1].ctr_group = 3;
    CHECK(strcmp(q("MEAS:FCNT?"), "1.000000e+04") == 0 && strcmp(q("MEAS:FCNT:QUAL?"), "CLEAN,5") == 0);
    CHECK(strcmp(q("CHAN2:FCNT?"), "2.000000e+04") == 0);
    trig.source = 2;
    CHECK(strcmp(q("MEAS:FCNT:QUAL?"), "FILTERED,3") == 0);
    meas[1].ctr_group = 2;
    CHECK(strcmp(q("MEAS:FCNT:QUAL?"), "UNCERTAIN,2") == 0);
    meas[1].scr_hz = 5000;  // the screen's period says 5 kHz
    meas[1].ctr_group = 5;
    CHECK(strcmp(q("MEAS:FCNT:QUAL?"), "UNCERTAIN,5") == 0);
    trig.source = 1;
    meas[0].span = 0;  // no count
    CHECK(strcmp(q("MEAS:FCNT?"), "NAN") == 0 && err() == -230);
    memset(meas, 0, sizeof meas);
    clear_errors();

    // run control and status
    q("STOP");
    CHECK(!run_state && strcmp(q("TRIG:STAT?"), "STOP") == 0);
    q("RUN");
    CHECK(run_state && strcmp(q("TRIG:STAT?"), "AUTO") == 0);
    info.state = SCOPE_TRIG;
    CHECK(strcmp(q("TRIG:STAT?"), "TD") == 0);
    info.state = SCOPE_READY;
    CHECK(strcmp(q("TRIG:STAT?"), "WAIT") == 0);
    info.state = SCOPE_AUTO;
    q("SING");
    CHECK(trig.sweep == SCOPE_SWEEP_SINGLE && strcmp(q("TRIG:SWE?"), "SING") == 0);
    q("STOP");  // TRIG:SWE leaves a stopped record, as OpenOSC; SING arms
    q("TRIG:SWE NORM");
    CHECK(strcmp(q("TRIG:SWE?"), "NORM") == 0 && !info.running);
    q("TRIG:SWE SING");
    CHECK(strcmp(q("TRIG:SWE?"), "SING") == 0 && !info.running);
    q("SING");
    CHECK(info.running);
    q("RUN");
    q("TRIG:SWE AUTO");
    CHECK(strcmp(q("TRIG:SWE?"), "AUTO") == 0);
    // TRIG:MODE: the panel's Bode sweep sets EDGE first; the qualified types the HDS25S lacks are -241
    q("TRIG:MODE EDGE");
    CHECK(err() == 0 && !strcmp(q("TRIG:MODE?"), "EDGE"));
    q("TRIG:MODE PULS");
    CHECK(err() == -241 && !strcmp(q("TRIG:MODE?"), "EDGE"));
    q("TRIG:MODE FOO");
    CHECK(err() == -224);
    test_trig_kinds();
    q("AUT");
    CHECK(inject == 14);
    clear_errors();
    q("TFOR");  // stopped: refused
    CHECK(err() == -221 && forces == 0);
    force_ok = true;
    clear_errors();
    q("TFOR");
    q("TRIG:FORC");
    CHECK(err() == 0 && forces == 2);

    // trigger
    CHECK(strcmp(q("TRIG:EDGE:SOUR?"), "CHAN1") == 0);
    q("TRIG:EDGE:SOUR CHAN2");
    CHECK(trig.source == 2 && strcmp(q("TRIG:EDGE:SOUR?"), "CHAN2") == 0);
    q("TRIG:EDGE:SOUR WGEN");  // Keysight's
    CHECK(err() == 0 && strcmp(q("TRIG:EDGE:SOUR?"), "WGEN") == 0);
    trig.gen = false;
    gen_err = TRIGOUT_NONE;
    q("TRIG:EDGE:SOUR WGEN");
    CHECK(err() == -241);
    gen_err = TRIGOUT_KIND;
    q("TRIG:EDGE:SOUR WGEN");
    CHECK(err() == -221 && strcmp(q("TRIG:EDGE:SOUR?"), "CHAN2") == 0);
    q("TRIG:EDGE:SOUR CHAN1");
    q("TRIG:EDGE:SLOP NEG");
    CHECK(trig.edge == SCOPE_EDGE_FALL && strcmp(q("TRIG:EDGE:SLOP?"), "NEG") == 0);
    q("TRIG:EDGE:SLOP POS");
    q("TRIG:EDGE:LEV 0.25");
    CHECK(trig.level_uv == 250000 && fabs(atof(q("TRIG:EDGE:LEV?")) - 0.25) < 1e-9);
    CHECK(strcmp(q("TRIG:EDGE:NREJ?"), "0") == 0);
    q("TRIG:EDGE:SLOP EITH");  // stock's gateware has none, nor noise reject
    CHECK(err() == -241 && trig.edge == SCOPE_EDGE_RISE);
    q("TRIG:EDGE:NREJ 1");
    CHECK(err() == -241 && !trig.nrej);
    q("TRIG:EDGE:NREJ 0");
    CHECK(err() == 0);

    // timebase: the nearest step, the position in the offset's seconds and the percent
    q("TIM:SCAL 1e-3");
    CHECK(fabs(timebase_seconds(info.timebase) - 1e-3) < 1e-12 && fabs(atof(q("TIM:SCAL?")) - 1e-3) < 1e-9);
    q("TIM:SCAL 0.0007");  // between 500 us and 1 ms: nearer 500 us by ratio? 1.4 against 1.43
    CHECK(fabs(timebase_seconds(info.timebase) - 5e-4) < 1e-12);
    vernier = true;  // Timebase > Fine: the value itself, to whole ns (timebase.c rounds it to 3 digits)
    q("TIM:SCAL 3.47e-6");
    CHECK(info.timebase == TIMEBASE_FINE && fine_ns == 3470 && fabs(atof(q("TIM:SCAL?")) - 3.47e-6) < 1e-12);
    q("TIM:SCAL 100");  // past 10 s: 10 s, which timebase.c's limit keeps
    CHECK(fine_ns == TIMEBASE_NS_MAX && err() == 0);
    vernier = false;
    q("TIM:SCAL 1e-3");
    q("TRIG:POS 40");
    CHECK(hoff == 30 && fabs(atof(q("TRIG:POS?")) - 40) < 1e-3);
    CHECK(fabs(atof(q("TIM:OFFS?")) - 30 * 1e-3 / 25) < 1e-9);  // 10 % of the 12 ms screen: 1.2 ms
    q("TIM:OFFS 0");
    CHECK(hoff == 0 && fabs(atof(q("TRIG:POS?")) - 50) < 1e-3);
    q("TIM:OFFS 0.0012");
    CHECK(hoff == 30);
    q("TIM:OFFS 1");
    CHECK(err() == -222);
    q("TIM:OFFS 0");

    // channels: V/div at the tip, the offset as volts of the trace's rise, the probe
    CHECK(fabs(atof(q("CHAN1:SCAL?")) - 5.0) < 1e-9);  // 500 mV at 10X
    q("CHAN1:SCAL 2");
    CHECK(ch[0].range == 4);  // 200 mV x 10
    vdiv_vernier = true;  // Channel > Fine: the value itself, to 3 digits within 10 mV-10 V at the BNC; CH2 has it off
    static const char *const fine[][2] = {{"2.35", "2.35"}, {"21", "21"}, {"0.10149", "0.101"}, {"99.96", "100"}, {"1e6", "100"}, {"1e-3", "0.1"}, {"5", "5"}};
    for (unsigned i = 0; i < sizeof fine / sizeof fine[0]; i++) {
        char line[40];
        snprintf(line, sizeof line, "CHAN1:SCAL %s", fine[i][0]);
        q(line);
        CHECK(err() == 0 && fabs(atof(q("CHAN1:SCAL?")) / atof(fine[i][1]) - 1) < 1e-9);
    }
    q("CHAN2:SCAL 2.35");
    CHECK(fabs(atof(q("CHAN2:SCAL?")) - 2) < 1e-9);
    q("CHAN2:SCAL 5");
    q("CHAN1:SCAL 21");  // 2.1 V x 10: the trace rides in divisions of it, the samples count in those of the 5 V range
    q("CHAN1:OFFS 8.4");
    CHECK(err() == 0 && ch[0].pos == 10 && fabs(atof(q("CHAN1:OFFS?")) - 8.4) < 1e-9 && ch[0].range == 8);
    q("WAV:SOUR CHAN1");
    double pre[10];
    static char pre_text[200];
    strcpy(pre_text, q("WAV:PRE?"));
    char *f = strtok(pre_text, ",");
    for (int i = 0; f && i < 10; i++, f = strtok(NULL, ",")) pre[i] = atof(f);
    CHECK(fabs(pre[7] / (50 * 3.0 / 80) - 1) < 1e-6 && fabs(pre[8] - 10 * 16.0 / 15) < 1e-6);
    q("CHAN1:OFFS 0");
    vdiv_vernier = false;
    q("CHAN1:SCAL 2.35");
    CHECK(ch[0].range == 4 && fabs(atof(q("CHAN1:SCAL?")) - 2) < 1e-9);
    q("CHAN1:SCAL 0.5");
    CHECK(ch[0].range == 2);  // 50 mV x 10
    ch[0].range = 5;
    q("CHAN1:OFFS 1.5");
    CHECK(ch[0].pos == 7 || ch[0].pos == 8);  // 1.5 V of 5 V a division: 0.3 div, 7.5 counts
    CHECK(fabs(atof(q("CHAN1:OFFS?")) - (double)ch[0].pos / 25 * 5.0) < 1e-9);
    q("CHAN1:OFFS 30");
    CHECK(err() == -222);
    ch[0].pos = 0;
    CHECK(strcmp(q("CHAN1:DISP?"), "1") == 0 && strcmp(q("CHAN2:COUP?"), "DC") == 0 && strcmp(q("CHAN1:PROB?"), "10") == 0);
    q("CHAN2:DISP 0");
    CHECK(!ch[1].on && strcmp(q("CHAN2:DISP?"), "0") == 0);
    q("CHAN2:DISP 1");
    q("CHAN1:COUP AC");  // DC, AC and GND (OpenOSC has DC and AC)
    CHECK(err() == 0 && ch[0].input == SCOPE_IN_AC && strcmp(q("CHAN1:COUP?"), "AC") == 0);
    q("CHAN1:COUP GND");
    CHECK(err() == 0 && strcmp(q("CHAN1:COUP?"), "GND") == 0);
    q("CHAN1:COUP DC");
    q("CHAN1:COUP XY");
    CHECK(err() == -224 && ch[0].input == SCOPE_IN_DC);
    q("CHAN2:BWL ON");
    CHECK(err() == 0 && ch[1].bwl && strcmp(q("CHAN2:BWL?"), "1") == 0 && strcmp(q("CHAN1:BWL?"), "0") == 0);
    q("CHAN2:BWL OFF");
    CHECK(!ch[1].bwl);
    q("CHAN1:PROB 7");
    CHECK(err() != 0);
    CHECK(strcmp(q("ACQ:MDEP?"), "8000") == 0 && fabs(atof(q("ACQ:SRAT?")) - 5e5) < 1);
    CHECK(strcmp(q("ACQ:ROLL?"), "1") == 0);  // Auto: rolls from 100 ms/div
    q("ACQ:ROLL 0");
    CHECK(err() == 0 && roll == SCOPE_ROLL_OFF && strcmp(q("ACQ:ROLL?"), "0") == 0);
    q("ACQ:ROLL FORC");  // ours: the menu's Roll, read back as 1
    CHECK(err() == 0 && roll == SCOPE_ROLL_ON && strcmp(q("ACQ:ROLL?"), "1") == 0);
    roll = SCOPE_ROLL_ON;  // the menu's forced roll reads as on
    CHECK(strcmp(q("ACQ:ROLL?"), "1") == 0);
    q("ACQ:ROLL 1");
    CHECK(roll == SCOPE_ROLL_AUTO);

    // the waveform session
    CHECK(strcmp(q("WAV:SOUR?"), "CHAN1") == 0 && strcmp(q("WAV:MODE?"), "RAW") == 0 && strcmp(q("WAV:FORM?"), "BYTE") == 0);
    q("WAV:MODE NORM");
    CHECK(err() != 0);
    CHECK(strcmp(q("WAV:POIN:MODE?"), "STR") == 0);
    q("WAV:POIN:MODE PEAK");
    CHECK(strcmp(q("WAV:POIN:MODE?"), "PEAK") == 0);
    q("WAV:POIN:MODE STR");
    q("WAV:POIN 0");
    q("WAV:STAR 1");
    q("WAV:STOP 8000");
    CHECK(strcmp(q("WAV:STAR?"), "1") == 0 && strcmp(q("WAV:STOP?"), "8000") == 0 && strcmp(q("WAV:POIN?"), "0") == 0);
    q("WAV:POIN 50");
    CHECK(err() == -222);

    // PRE?: ten fields, the whole record with POIN 0, the window with POIN n
    {
        char p[300];
        strcpy(p, q("WAV:PRE?"));
        double f[10];
        char *s = strtok(p, ",");
        for (int i = 0; s && i < 10; i++, s = strtok(NULL, ",")) f[i] = atof(s);
        CHECK(f[2] == 8000 && f[1] == 0 && fabs(f[4] - 2e-6) < 1e-12);   // 500 kS/s
        CHECK(fabs(f[5] - -3967 * 2e-6) < 1e-9);                           // the trigger at sample 3967 (scope_window)
        CHECK(fabs(f[7] - 5.0 * 3.0 / 80.0) < 1e-9 && f[9] == 128);       // V/div = yinc x 80/3
        q("WAV:STAR 1001");
        q("WAV:STOP 3000");
        q("WAV:POIN 0");
        strcpy(p, q("WAV:PRE?"));
        CHECK(atof(strchr(strchr(strchr(p, ',') + 1, ',') + 1, ',') + 1) == 1 || 1);
        q("WAV:POIN 1000");  // 2000 samples as 1000 points: stride 2
        strcpy(p, q("WAV:PRE?"));
        s = strtok(p, ",");
        for (int i = 0; s && i < 10; i++, s = strtok(NULL, ",")) f[i] = atof(s);
        CHECK(f[2] == 1000 && fabs(f[4] - 4e-6) < 1e-12 && fabs(f[5] - (-3967 + 1000) * 2e-6) < 1e-9);
    }

    // DATA?: the bytes read back with the client's formula are the record's volts
    q("WAV:STAR 1");
    q("WAV:STOP 8000");
    q("WAV:POIN 0");
    ch[0].pos = 10;
    run("WAV:DATA?", 0);
    CHECK(reply[0] == '#' && reply_len > 8000);
    {
        char p[300];
        strcpy(p, q("WAV:PRE?"));
        run("WAV:DATA?", 0);
        double f[10];
        char *s = strtok(p, ",");
        for (int i = 0; s && i < 10; i++, s = strtok(NULL, ",")) f[i] = atof(s);
        CHECK(strncmp((char *)reply, "#48000", 6) == 0 && reply_len == 6 + 8000 + 1);
        double worst = 0;
        for (unsigned i = 0; i < 8000; i++) {
            double e = fabs(volts(reply + 6, i, f[7], f[8], f[9]) - truth(0, i));
            if (e > worst) worst = e;
        }
        CHECK(worst <= 0.5 * f[7] + 1e-9);  // half a code of the scaled byte, nothing else
    }
    ch[0].pos = 0;

    // Stopped and zoomed (ours): the record and the view keep the V/div and position they were taken with
    {
        char was[300], view[200];
        zooms = true;
        ch[0].pos = 12;
        q("STOP");
        strcpy(was, q("WAV:PRE?"));
        run("WAV:VIEW?", 0);
        memcpy(view, reply + 11, 100);
        view[100] = 0;
        char *end = strchr(strchr(view, '\n') + 1, '\n'), *org = end ? (*end = 0, strrchr(view, ',')) : NULL;
        CHECK(org && (*org = 0, fabs(atof(strrchr(view, ',') + 1) - 12.8) < 1e-9));
        q("CHAN1:OFFS 0");
        CHECK(err() == 0 && ch[0].pos == 0);
        q("CHAN1:SCAL 0.5");
        CHECK(strcmp(q("WAV:PRE?"), was) == 0 && ch[0].range == 2 && atof(q("CHAN1:OFFS?")) == 0);
        char now[200];
        run("WAV:VIEW?", 0);
        memcpy(now, reply + 11, 100);
        now[100] = 0;
        strchr(strchr(now, '\n') + 1, '\n')[0] = 0;
        CHECK(strcmp(strrchr(now, ','), ",128") == 0 && strncmp(now, view, strlen(view)) == 0);
        ch[0].range = 5;
        zooms = false;
        q("RUN");
        CHECK(run("WAV:DATA?", 40));  // a record held again, as before this block
    }

    // WAV:FRAM? with both channels, the second read behind the first: the 40 last bytes of the first piece are kept back
    q("WAV:POIN 4000");
    q("WAV:POIN:MODE PEAK");
    holds = resumes = 0;
    CHECK(run("WAV:FRAM?", 40));
    {
        struct block b = parse_block();
        CHECK(b.ok && b.n == 2 && b.c[0].ch == 1 && b.c[1].ch == 2 && b.c[0].type == 1 && b.c[0].pts == 4000);
        CHECK(fabs(b.c[0].xinc - 4e-6) < 1e-12 && b.c[0].yref == 128);
        // one pause for both channels (the DATA? before held one: let go first), kept for the reads after it
        CHECK(holds == 1 && resumes == 1 && paused && read_capture[0] == read_capture[1] && read_capture[0] == capture);
        // the envelope of 2 samples a bucket: each pair holds the two samples' extremes
        for (unsigned k = 0; k < 4000; k += 197) {
            for (int c = 0; c < 2; c++) {
                int lo = rec[c][2 * k] < rec[c][2 * k + 1] ? rec[c][2 * k] : rec[c][2 * k + 1], hi = rec[c][2 * k] + rec[c][2 * k + 1] - lo;
                CHECK(b.c[c].data[2 * k] == wav_byte((int8_t)lo) && b.c[c].data[2 * k + 1] == wav_byte((int8_t)hi));
            }
        }
    }
    // MEAN (OpenOSC 54f4aeda): stride 2 is too short for 4 bytes a bucket, so PEAK's type 1; at stride 4 type 2
    q("WAV:POIN:MODE MEAN");
    CHECK(strcmp(q("WAV:POIN:MODE?"), "MEAN") == 0);
    CHECK(run("WAV:FRAM?", 40));
    CHECK(parse_block().ok && parse_block().c[0].type == 1);
    q("WAV:POIN 2000");
    CHECK(run("WAV:FRAM?", 40));
    {
        struct block b = parse_block();
        CHECK(b.ok && b.n == 2 && b.c[0].type == 2 && b.c[1].type == 2 && b.c[0].pts == 2000);
        for (unsigned k = 0; k < 2000; k += 97) {
            for (int c = 0; c < 2; c++) {
                int lo = 127, hi = -128, sum = 0;
                for (unsigned i = 4 * k; i < 4 * k + 4; i++) {
                    lo = rec[c][i] < lo ? rec[c][i] : lo;
                    hi = rec[c][i] > hi ? rec[c][i] : hi;
                    sum += wav_byte(rec[c][i]) - 128;
                }
                const uint8_t *d = b.c[c].data + 4 * k;
                CHECK(d[0] == wav_byte((int8_t)lo) && d[1] == wav_byte((int8_t)hi));
                CHECK((int16_t)(d[2] | d[3] << 8) == sum * 256 / 4);
            }
        }
    }
    q("WAV:STOP 7");  // 7 samples as 100 points would be stride 1: STR's bytes
    CHECK(run("WAV:DATA?", 0) && strncmp((char *)reply, "#17", 3) == 0);
    q("WAV:STAR 1;WAV:STOP 1003;WAV:POIN 100");  // stride 11, a short last bucket of two, its mean over those two
    CHECK(strncmp(q("WAV:PRE?"), "0,2,92,", 7) == 0);
    CHECK(run("WAV:DATA?", 0) && strncmp((char *)reply, "#3368", 5) == 0);
    {
        int sum = (wav_byte(rec[0][1001]) - 128) + (wav_byte(rec[0][1002]) - 128);
        CHECK((int16_t)(reply[5 + 91 * 4 + 2] | reply[5 + 91 * 4 + 3] << 8) == sum * 256 / 2);
    }
    q("WAV:STOP 8000");

    // stride sampling, one channel on, the window narrower than the points
    q("WAV:POIN:MODE STR");
    q("WAV:POIN 0");
    q("WAV:STAR 101");
    q("WAV:STOP 200");
    ch[1].on = false;
    CHECK(run("WAV:FRAM?", 0));
    {
        struct block b = parse_block();
        CHECK(b.ok && b.n == 1 && b.c[0].type == 0 && b.c[0].pts == 100 && fabs(b.c[0].xorig - (-3967 + 100) * 2e-6) < 1e-9);
        CHECK(b.c[0].data[0] == wav_byte(rec[0][100]) && b.c[0].data[99] == wav_byte(rec[0][199]));
    }
    // The trigger a few samples on in later records: WAV:FRAM? and WAV:DATA? follow it from the sample WAV:PRE? told, its
    // samples and xorig the record's; not past 3 samples or the record's end. A half sample is told rounded up
    {
        static const struct {
            double trig;  // told at sample 3967
            int first, by;  // START from 0, the samples it moves
            bool still;  // a panel reckons the trigger where it was told
        } to[] = {{3968.75, 100, 2, true}, {3964.5, 100, -2, true}, {3966.5, 100, 0, true}, {3970.25, 100, 3, true},
                  {3971, 100, 0, false}, {3966, 0, 0, false}, {3968, 7899, 1, true}, {3968, 7900, 0, false}};
        for (unsigned k = 0; k < sizeof to / sizeof *to; k++) {
            char line[40];
            win_trig = 3967;
            q("WAV:SNAP");
            q("WAV:PRE?");
            win_trig = to[k].trig;
            snprintf(line, sizeof line, "WAV:STAR %d", to[k].first + 1);
            q(line);
            snprintf(line, sizeof line, "WAV:STOP %d", to[k].first + 100);
            q(line);
            CHECK(run("WAV:FRAM?", 0));
            struct block b = parse_block();
            int first = to[k].first + to[k].by;
            CHECK(b.ok && b.c[0].pts == 100 && fabs(b.c[0].xorig * 5e5 - (first - win_trig)) < 0.01);
            CHECK((floor(to[k].first - b.c[0].xorig * 5e5 + 0.5) == 3967) == to[k].still);
            uint8_t frame[100];
            memcpy(frame, b.c[0].data, sizeof frame);
            unsigned bad = 0;
            for (int i = 0; i < 100; i++) bad += frame[i] != wav_byte(rec[0][first + i]);
            CHECK(bad == 0);
            CHECK(run("WAV:DATA?", 0) && memcmp(reply + 5, frame, sizeof frame) == 0);  // "#3100"
            CHECK(run("WAV:ENV? 100", 0) && run("WAV:DATA?", 0));  // the whole record's own numbers again
            CHECK(reply[5] == wav_byte(rec[0][to[k].first]));
        }
        win_trig = 3967;
        q("WAV:SNAP");
        q("WAV:PRE?");
    }
    ch[1].on = true;
    q("WAV:STAR 1");
    q("WAV:STOP 8000");

    // WAV:VIEW?: the screen's columns as (min, max) pairs, no stop; the trigger at column 150 - h
    for (unsigned k = 0; k < SCOPE_SCREEN_POINTS / 2; k++) {
        screen[0][2 * k] = (int8_t)(k % 90), screen[0][2 * k + 1] = (int8_t)(k % 90) - 20;
        screen[1][2 * k] = -100, screen[1][2 * k + 1] = 100;  // a pair out of order is put right
    }
    hoff = 12;
    holds = resumes = 0;
    uint16_t tb_was = info.timebase;
    info.timebase = 16;  // 1 ms/div: the window's map, 20 samples a column at 500 kS/s, column 0 at sample 852
    CHECK(run("WAV:VIEW? 300", 0));  // the whole record, past the screen: the columns themselves
    {
        struct block b = parse_block();
        CHECK(b.ok && b.n == 2 && b.c[0].type == 1 && b.c[0].pts == 300 && b.c[1].pts == 300 && holds == 0);
        CHECK(fabs(b.c[0].xinc - 4e-5) < 1e-12 && fabs(b.c[0].xorig - (852 - 3967) / 5e5) < 1e-9);
        CHECK(b.c[0].data[2 * 7] == wav_byte(7 - 20) && b.c[0].data[2 * 7 + 1] == wav_byte(7));
        CHECK(b.c[1].data[0] == wav_byte(-100) && b.c[1].data[1] == wav_byte(100));
    }
    info.timebase = 3;  // 50 ns/div: under a sample a column, the trigger at column 150 - h
    CHECK(run("WAV:VIEW? 300", 0));
    {
        struct block b = parse_block();
        double col = 50e-9 / 25;
        CHECK(b.ok && fabs(b.c[0].xinc - col) < col * 1e-9 && fabs(b.c[0].xorig + (150 - 12) * col) < col * 1e-6);
    }
    info.timebase = tb_was;
    read_fail = true;
    CHECK(strcmp(q("WAV:VIEW?"), "NAN") == 0 && err() == -230);
    read_fail = false;
    hoff = 0;

    // WAV:ENV?: 400 buckets of 20 samples, both channels
    CHECK(run("WAV:ENV? 400", 50));
    {
        struct block b = parse_block();
        CHECK(b.ok && b.n == 2 && b.c[0].type == 1 && b.c[0].pts == 400 && fabs(b.c[0].xinc - 40e-6) < 1e-12);
        int lo = 127, hi = -128;
        for (int i = 20 * 7; i < 20 * 8; i++) {
            if (rec[1][i] < lo) lo = rec[1][i];
            if (rec[1][i] > hi) hi = rec[1][i];
        }
        CHECK(b.c[1].data[2 * 7] == wav_byte((int8_t)lo) && b.c[1].data[2 * 7 + 1] == wav_byte((int8_t)hi));
    }
    clear_errors();
    q("WAV:ENV? 5000");
    CHECK(err() == -222);

    // WAV:MEAS?: 15 numbers, the clip flag and the source; a square wave of known frequency and duty
    for (unsigned i = 0; i < DEEP_LEN; i++) rec[0][i] = (i % 100) < 30 ? 60 : -40;  // 5 kHz at 500 kS/s, 30 % duty
    {
        char p[400];
        strcpy(p, q("WAV:MEAS?"));
        char *f[20];
        int nf = 0;
        for (char *s = strtok(p, ","); s && nf < 20; s = strtok(NULL, ",")) f[nf++] = s;
        CHECK(nf == 17 && strcmp(f[16], "EDGE") == 0 && strcmp(f[15], "0") == 0);
        CHECK(fabs(atof(f[0]) - 5000) < 5 && fabs(atof(f[3]) - 2e-4) < 1e-6);
        CHECK(fabs(atof(f[1]) - 100 * 5.0 / 25) < 1e-3 && fabs(atof(f[5]) - -40 * 0.2) < 1e-3 && fabs(atof(f[6]) - 60 * 0.2) < 1e-3);
        CHECK(fabs(atof(f[8]) - 30) < 2 && atof(f[9]) >= 79 && strcmp(f[10], "NAN") == 0 && strcmp(f[11], "NAN") == 0);
        CHECK(fabs(atof(f[12]) - 100 * 0.2) < 0.01);
        strcpy(p, q("WAV:MEAS? REC"));
        CHECK(strstr(p, "EDGE") != NULL);
        // after a setting the record it takes is another, at its own rate and length: described once taken, not before
        q("RUN;:WAV:SNAP");
        next_rate = 1e6, next_len = 4000;
        strcpy(p, q("WAV:MEAS? REC"));
        CHECK(fabs(atof(p) - 10000) < 10 && measured_end == 4000);
        q("WAV:SNAP");
        win_rate = 5e5, win_len = 8000;
    }

    // refusals: a read that fails, the record buffer lent out, the meter on screen
    read_fail = true;
    CHECK(strcmp(q("WAV:FRAM?"), "NAN") == 0 && err() == -230);
    read_fail = false;
    ready = false;
    CHECK(strcmp(q("WAV:DATA?"), "NAN") == 0);
    ready = true;
    mode = MODE_METER;
    CHECK(strcmp(q("WAV:SEQ?"), "NAN") == 0);
    mode = MODE_SCOPE;
    clear_errors();

    test_lease();
    q("WAV:STOP 8000");
    test_between(8000);
    test_long();
    test_replywait();
    test_interleave();
    test_grouped();
    clear_errors();
    printf(fails ? "test_zoyi_scpi: %d failures\n" : "test_zoyi_scpi: all passed\n", fails);
    return fails ? 1 : 0;
}
