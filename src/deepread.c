// The whole record of one channel and the buffer it goes to; the backend (scope_hw.h) reads it, and
// scope_deep_restore() puts the acquisition setup back.
#include "deepread.h"

#include "board.h"
#include "scope.h"
#include "scope_hw.h"
#include "uart_scpi.h"
#include "wav_calc.h"

static int8_t buf[DEEP_BUF_LEN] __attribute__((aligned(8)));  // aligned: lent to the meter's trend outside the scope
static struct deep_info info;
static uint32_t (*clk)(void);
static void (*idle_fn)(uint32_t waited_us);
static bool fresh_wait;
#define DEEP_FRESH_MAX_MS 400U

void deep_set_clock(uint32_t (*us)(void)) { clk = us; }
void deep_set_idle(void (*idle)(uint32_t waited_us)) { idle_fn = idle; }
const struct deep_info *deep_stats(void) { return &info; }
static uint32_t stamp(void) { return clk ? clk() : 0U; }
static void deep_waiting(void) {
    if (idle_fn) idle_fn(clk ? clk() - info.start_us : 0U);
}
static void deep_ready(void) { info.ready_us = stamp(); }


int8_t *deep_buffer(void) { return buf; }

int deep_read(int ch, int8_t *dst, unsigned n) { return deep_read_at(ch, dst, 0, n); }

void deep_set_fresh(bool on) { fresh_wait = on; }

// Running, the record the FPGA holds is whole only a record's length (and an eighth) after the acquisition's last restart,
// which the read before this one made; sooner a pause freezes a record with this run's samples at its head and the last
// one's behind them (the decode log saw the same frames again and again, 2026-12-20). Rolling or slower than the limit: no wait.
static void wait_fresh(void) {
    struct scope_info si;
    struct scope_window w;
    scope_info(&si);
    scope_window(&w);
    if (!fresh_wait || !si.running || si.state == SCOPE_STOP || w.roll || !(w.rate_hz > 0)) return;
    uint32_t need = (uint32_t)((float)w.len * 1125.0f / (float)w.rate_hz) + 5U;  // ms: a record, an eighth, 5 ms
    if (need > DEEP_FRESH_MAX_MS) return;
    while (board_millis() - si.setup_ms < need) {
        board_watchdog_feed();
        scope_relay_poll();
        deep_waiting();
    }
}

int deep_read_at(int ch, int8_t *dst, uint32_t first, unsigned n) {
    struct scope_window w;
    scope_window(&w);
    if (first > w.len) first = w.len;
    if (n > w.len - first) n = w.len - first;
    if (n > DEEP_LEN) n = DEEP_LEN;
    info.ready_wait_ms = 0;
    info.waiting = deep_waiting;
    info.ready = deep_ready;
    info.start_us = stamp();  // before deep_hold(): its wait for 3E counts
    wait_fresh();
    // Stopped while reading: a capture finishing mid-read reset the window after the first block, and the
    // rest came at the screen's step (edges 25x too close, 2026-11-29). Nested in deep_hold() it is a no-op.
    bool held = deep_hold();
    struct scope_info si;
    scope_info(&si);
    if (!held && si.running && !scope_paused()) {  // refused (ours: busy_ms, stopping): a restore would restart
        info.timeouts++;                             // the capture under way, which a Stop may be waiting for
        return -1;
    }
    info.ready_us = stamp();  // held, so the record is whole; stock's backend stamps again when 4E says so
    bool ok = scope_hw->record(ch, dst, first, n, w.len, &info);
    info.done_us = stamp();
    scope_deep_restore();
    deep_resume(held);
    if (!ok) {
        info.timeouts++;
        return -1;
    }
    info.reads++;
    return (int)n;
}

bool deep_measure(int ch, uint32_t first, uint32_t end, float rate, float vdiv, int pos, struct wav_meas *m) {
    if (end <= DEEP_LEN) {  // stock's record as ever: from its start, in one read
        if (deep_read(ch, buf, end) < 0) return false;
        wav_measure(buf, first, end, rate, vdiv, pos, m);
        return true;
    }
    struct wav_acc a;
    wav_acc_begin(&a, pos);
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t i = first; i < end; i += DEEP_LEN) {
            unsigned n = end - i < DEEP_LEN ? end - i : DEEP_LEN;
            if (deep_read_at(ch, buf, i, n) != (int)n) return false;
            if (pass) wav_acc_edges(&a, buf, n);
            else wav_acc_levels(&a, buf, n);
            uart_link_poll();  // the bridge's bytes into the line queue (no command runs): its ring holds 14 ms
        }
        if (!pass) wav_acc_middle(&a);
    }
    wav_acc_end(&a, rate, vdiv, m);
    return true;
}

void deep_cut_shown(struct deep_cut *c, unsigned n) {
    struct scope_window w;
    scope_window(&w);
    *c = (struct deep_cut){0, 1, w.len < n ? w.len : n, false};
    if (w.len <= n) return;  // stock's 8000: all of it
    struct scope_display d;
    scope_display(&d);
    uint32_t span = d.map_span > 0 ? (uint32_t)d.map_span : w.len;
    span = span < w.len ? span : w.len;
    c->peak = w.peak;  // the record's format, not the menu's mode
    c->stride = (span + n - 1U) / n;
    if (w.len / c->stride < n) c->n = w.len / c->stride & ~1U;
    int64_t all = (int64_t)c->n * c->stride, first = (int64_t)d.map_start + d.map_span / 2 - all / 2;
    if (w.roll) first = (int64_t)w.len - all;
    first = first < 0 ? 0 : first > (int64_t)w.len - all ? (int64_t)w.len - all : first;
    c->first = (uint32_t)first & ~1U;  // a peak pair's maximum comes first
}

int deep_read_cut(int ch, int8_t *dst, const struct deep_cut *c) {
    if (c->stride <= 1) return deep_read_at(ch, dst, c->first, c->n);
    uint32_t unit = c->peak ? 2U : 1U, take = c->stride * unit;  // values read for `unit` kept, in place behind them
    for (uint32_t k = 0; k < c->n;) {
        uint32_t room = (DEEP_BUF_LEN - k) / take, left = (c->n - k) / unit;
        room = room < DEEP_LEN / take ? room : DEEP_LEN / take;
        if (room > left) room = left;
        if (!room) return -1;
        if (deep_read_at(ch, dst + k, c->first + k * c->stride, room * take) != (int)(room * take)) return -1;
        const int8_t *s = dst + k;
        for (uint32_t i = 0; i < room; i++, s += take) {
            int8_t v0 = s[0], v1 = s[1];
            for (uint32_t j = 2; c->peak && j < take; j += 2) {
                if (s[j] > v0) v0 = s[j];
                if (s[j + 1] < v1) v1 = s[j + 1];
            }
            dst[k++] = v0;
            if (c->peak) dst[k++] = v1;
        }
        uart_link_poll();  // as deep_measure
    }
    return (int)c->n;
}

// Stop's and Run's writes as a pause: the screen and the status keep reading running (scope_pause)
bool deep_hold(void) {
    info.stopped_for_pair = scope_pause(true);
    if (!info.stopped_for_pair) return false;
    scope_hw->wait_stop();
    return true;
}

void deep_resume(bool was_running) {
    if (was_running) scope_pause(false);
}
