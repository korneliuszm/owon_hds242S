#include "logs_app.h"

#include <string.h>

#include "clock.h"
#include "deepread.h"
#include "hot.h"
#include "log.h"
#include "meter.h"
#include "meter_ui.h"
#include "meterclamp.h"
#include "mlog.h"
#include "res.h"
#include "scope.h"
#include "shots.h"
#include "waves.h"

static unsigned interval;
static bool told;            // the log's own end reported
static uint32_t saved_stops;  // the capture a requested record belongs to (scope_info.stops at the Save)

static struct deep_cut cut;   // its values of a record longer than a slot: those that cover the screen

static int cut_read(int ch, int8_t *dst, unsigned n) {
    int got = deep_read_cut(ch, dst, &cut);
    return got == (int)n ? got : -1;
}

void logs_app_init(void) {
    mlog_init();
    waves_init(cut_read, deep_buffer());
}

static bool running(uint32_t *stops) {
    struct scope_info si;
    scope_info(&si);
    if (stops) *stops = si.stops;
    return si.running;
}

SLOW void logs_app_saved(bool scope, uint32_t now) {
    struct scope_window w;
    scope_window(&w);
    if (!scope || running(&saved_stops) || w.roll || !(w.rate_hz > 0) || w.len == 0) return;  // a rolling record's order is unknown
    struct wave_meta m;
    memset(&m, 0, sizeof m);
    shots_request_id(&m.seq, &m.ms);
    deep_cut_shown(&cut, DEEP_LEN);
    m.len = cut.n;
    m.rate = (float)w.rate_hz / (float)cut.stride;
    m.trig = (float)((w.trig - cut.first) / cut.stride);
    m.when = clock_local_now(now);
    for (int ch = 1; ch <= 2; ch++) {
        struct scope_channel c;
        scope_channel(ch, &c);
        if (!c.on) continue;
        m.chmask |= (uint8_t)(1U << (ch - 1));
        m.vdiv[ch - 1] = (float)scope_range_mv(c.rec_range) * (float)c.probe * 1e-3f;  // the record's V/div
        m.pos[ch - 1] = c.rec_pos;
    }
    if (!waves_request(&m)) log_printf("waveform record not taken");
}

static void meter_sample(struct mlog_sample *s) {
    struct meter_reading r;
    memset(s, 0, sizeof *s);
    s->func = (uint8_t)meter_target();
    if (!meter_latest(&r) || meter_link() != METER_LINK_OK || meter_busy()) return;
    s->have = true;
    s->func = (uint8_t)r.d.func;
    s->ol = r.d.count == 0xFFFFU;
    s->value = (float)r.d.value;
    int32_t clamp = meter_ui_clamp_in(r.d.func);
    if (clamp) {  // in amperes, as shown
        s->func = r.d.ac ? METER_LOG_CLAMP_AC : METER_LOG_CLAMP_DC;
        s->value *= (float)meterclamp_per_volt(clamp);
    }
}

void logs_app_poll(uint32_t now, bool scope_shown, bool meter_shown) {
    // The record waits for its shot: read once the shot is stored and the buffer is free. Dropped if the shot failed,
    // the scope ran or captured again meanwhile, or the scope screen was left (the meter's trend lives in the buffer).
    bool ok = false, cancel = false;
    if (waves_busy()) {
        uint32_t seq, ms, stops;
        shots_request_id(&seq, &ms);
        cancel = !scope_shown || running(&stops) || stops != saved_stops ||
                 (!shots_busy() && waves_waiting() && !shots_has(seq));
        ok = !cancel && !shots_busy() && res_wave_may_read();
    }
    waves_poll(ok, cancel);

    if (mlog_running() && !meter_shown) {
        mlog_stop();
        log_printf("meter log: stopped (left the meter)");
    }
    struct mlog_sample s;
    meter_sample(&s);
    mlog_poll(now, &s);
}

bool logs_app_meter_log(void) { return mlog_running(); }

SLOW bool logs_app_set_meter_log(bool on, uint32_t now) {
    if (!on) {
        mlog_stop();
        return true;
    }
    told = false;
    if (!mlog_start(interval, now)) return false;
    log_printf("meter log: started, every %s", mlog_interval_name(interval));
    return true;
}

unsigned logs_app_interval(void) { return interval; }
void logs_app_set_interval(unsigned i) { interval = i < MLOG_INTERVALS ? i : 0U; }

bool logs_app_take_message(char *buf, unsigned cap) {
    enum mlog_end e = mlog_last_end();
    if (told || mlog_running() || (e != MLOG_END_FULL && e != MLOG_END_FAILED) || cap < 12) return false;
    told = true;
    strcpy(buf, e == MLOG_END_FULL ? "Log full" : "Log failed");
    return true;
}
