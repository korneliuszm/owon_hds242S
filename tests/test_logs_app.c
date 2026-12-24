// logs_app.c with the real waves.c and mlog.c on the fake chip and a fake scope, shots and meter: a Save's record is
// stored once its shot is, and dropped when the scope screen is left, the scope runs or another capture ends meanwhile,
// or the shot failed (the meter's trend shares the record buffer, and a record must match its picture); the meter log
// stops off the meter screen.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "dataflash.h"
#include "deepread.h"
#include "fake_dataflash.h"
#include "log.h"
#include "logs_app.h"
#include "meter.h"
#include "meter_ui.h"
#include "mlog.h"
#include "res.h"
#include "scope.h"
#include "shots.h"
#include "waves.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

// --- fakes -------------------------------------------------------------------------------------------------------
static int8_t record[DEEP_LEN];
static unsigned reads;
static bool sc_running, shot_busy, shot_ok = true, buf_free = true;
static uint32_t sc_stops = 1, shot_seq = 7;

int8_t *deep_buffer(void) { return record; }
// A record of 32768 values, 6500 of them taken every 5th from 100 on (deepread.c's choice: test_scope_hw)
static struct deep_cut taken;
void deep_cut_shown(struct deep_cut *c, unsigned n) {
    CHECK(n == DEEP_LEN);
    *c = (struct deep_cut){.first = 100, .stride = 5, .n = 6500};
}
int deep_read_cut(int ch, int8_t *dst, const struct deep_cut *c) {
    reads++;
    taken = *c;
    for (unsigned i = 0; i < c->n; i++) dst[i] = (int8_t)(i * (unsigned)ch);
    return (int)c->n;
}
void log_printf(const char *fmt, ...) { (void)fmt; }
bool res_wave_may_read(void) { return buf_free; }
void scope_info(struct scope_info *s) {
    memset(s, 0, sizeof *s);
    s->running = sc_running;
    s->stops = sc_stops;
}
void scope_window(struct scope_window *w) {
    memset(w, 0, sizeof *w);
    w->rate_hz = 1e6;
    w->len = 32768;
    w->trig = 16384;
}
void scope_channel(int ch, struct scope_channel *c) {
    memset(c, 0, sizeof *c);
    c->on = true;
    c->rec_range = 5;
    c->probe = 1;
    c->rec_pos = (int16_t)(ch * 10);  // moved since on the screen
    c->pos = 0;
}
uint32_t scope_range_mv(int r) { return (uint32_t)r * 100U; }
bool shots_busy(void) { return shot_busy; }
void shots_request_id(uint32_t *seq, uint32_t *ms) {
    *seq = shot_seq;
    *ms = 1000U + shot_seq;
}
bool shots_has(uint32_t seq) { return shot_ok && seq == shot_seq; }
static bool clamp_ac;
static int32_t clamp;  // meter_ui.c's clamp on the volts, 0 none
int32_t meter_ui_clamp_in(enum meter_func f) { return f == METER_DCV ? clamp : 0; }
bool meter_latest(struct meter_reading *r) {
    memset(r, 0, sizeof *r);
    r->d.func = METER_DCV;
    r->d.value = 1.5;
    r->d.ac = clamp_ac;
    return true;
}
enum meter_link meter_link(void) { return METER_LINK_OK; }
enum meter_func meter_target(void) { return METER_DCV; }
bool meter_busy(void) { return false; }

// --- the test ----------------------------------------------------------------------------------------------------
static uint32_t now;
static void pass(bool scope, bool meter) {
    now++;
    fd.now_ns += 1000000U;
    logs_app_poll(now, scope, meter);
}
static void run(unsigned n, bool scope, bool meter) {
    for (unsigned i = 0; i < n; i++) pass(scope, meter);
}
static bool stored(void) {
    struct wave_meta m;
    unsigned slot;
    return waves_find(shot_seq, 1000U + shot_seq, &m, &slot);
}

// A Save while stopped: the shot takes a while, then its record follows
static void save(void) {
    shot_seq++;
    shot_busy = true;
    logs_app_saved(true, now);
    CHECK(waves_busy());
}

int main(void) {
    fd_reset();
    df_init(&fd_bus);
    CHECK(df_open() == DF_READY);
    logs_app_init();
    run(100, true, false);

    // the plain case: held while the shot is stored and while the buffer is lent elsewhere, then stored
    save();
    run(200, true, false);
    CHECK(reads == 0 && waves_busy());
    shot_busy = false;
    buf_free = false;
    run(200, true, false);
    CHECK(reads == 0 && waves_busy());
    buf_free = true;
    run(2000, true, false);
    CHECK(reads == 2 && !waves_busy() && stored());
    struct wave_meta m;  // the file's time axis is of the values kept
    unsigned slot;
    CHECK(taken.stride == 5 && waves_find(shot_seq, 1000U + shot_seq, &m, &slot) && m.len == 6500);
    CHECK(m.rate == 2e5f && m.trig == 3256.8f);

    // the scope screen left while the shot is stored: dropped at once, never read (the meter's trend is in the buffer)
    reads = 0;
    save();
    run(50, true, false);
    pass(false, true);
    CHECK(!waves_busy() && reads == 0);
    shot_busy = false;
    run(2000, false, true);
    CHECK(reads == 0 && !stored());

    // another capture ended (Run, Stop) during the save: the record would not match its picture
    save();
    sc_stops++;
    shot_busy = false;
    run(2000, true, false);
    CHECK(!waves_busy() && reads == 0 && !stored());

    // the scope running again, and a shot that failed: dropped
    save();
    sc_running = true;
    run(10, true, false);
    CHECK(!waves_busy());
    sc_running = false;
    save();
    shot_ok = false;
    shot_busy = false;
    run(2000, true, false);
    CHECK(!waves_busy() && !stored() && reads == 0);
    shot_ok = true;

    // a Save while running or on the meter screen asks for no record
    sc_running = true;
    shot_seq++;
    logs_app_saved(true, now);
    CHECK(!waves_busy());
    sc_running = false;
    logs_app_saved(false, now);
    CHECK(!waves_busy());

    // the meter log: runs on the meter screen, stops when it is left
    CHECK(logs_app_set_meter_log(true, now) && logs_app_meter_log());
    run(3000, false, true);
    struct mlog_view v;
    mlog_view(&v);
    CHECK(v.rows >= 2U);
    uint32_t tenths, rows = v.rows;
    enum meter_func f;
    float x;
    CHECK(mlog_row(v.session, rows - 1U, &tenths, &f, &x) && f == METER_DCV && x == 1.5f);
    for (int ac = 0; ac < 2; ac++) {  // a clamp: amperes, 1.5 V at 100 mV/A, with codes of their own
        clamp = 10000, clamp_ac = ac;
        run(1100, false, true);
        mlog_view(&v);
        CHECK(v.rows > rows && mlog_row(v.session, v.rows - 1U, &tenths, &f, &x) && x == 15.0f);
        CHECK((unsigned)f == (ac ? METER_LOG_CLAMP_AC : METER_LOG_CLAMP_DC));
        rows = v.rows;
    }
    clamp = 0;
    pass(true, false);
    CHECK(!logs_app_meter_log());
    CHECK(fd.violations == 0);

    printf(fails ? "test_logs_app: %d failures\n" : "test_logs_app: all passed\n", fails);
    return fails ? 1 : 0;
}
