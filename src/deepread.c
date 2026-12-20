// Stock's whole-record read (08023F00, window 0804160C, blocks 0803EFCC), our code. Writes bypass scope.c's
// trace, as the screen readout's do; scope_deep_restore() puts the acquisition setup back.
#include "deepread.h"

#include "board.h"
#include "fpga.h"
#include "log.h"
#include "scope.h"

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
static void idle(void) {
    if (idle_fn) idle_fn(clk ? clk() - info.start_us : 0U);
}

int8_t *deep_buffer(void) { return buf; }

static void wr32(uint8_t reg, uint32_t v) {  // low half first, as stock's 080153FA
    fpga_write(reg, (uint16_t)v);
    fpga_write((uint8_t)(reg + 1), (uint16_t)(v >> 16));
}

// Stock's 080237F0: poll every pass until 1; the watchdog is fed while waiting
static bool wait_flag(uint8_t reg, uint32_t *waited) {
    uint32_t t0 = board_millis();
    bool ok;
    while (!(ok = fpga_read(reg) == 1) && board_millis() - t0 < DEEP_TIMEOUT_MS) {
        board_watchdog_feed();
        scope_relay_poll();  // a range change's relay pulse still ends after 400 ms, not when the read does
        idle();
    }
    *waited = board_millis() - t0;
    return ok;
}

// 4E after 39 = 1. V12's FPGA raises it only after 11 = 1, written once the paused acquisition lets it take, which
// one write at a fixed delay missed at some timebases: 11 = 1 every ms until 4E came in 7 of 7 tries, after 1-14 ms
// (500 us/div 7-9 ms; a program in RAM, 2026-12-20, hds242s/docs/port-v12-differences.md).
static bool wait_mode(uint32_t *waited) {
#ifdef BOARD_HDS242S_V12
    uint32_t t0 = board_millis(), poked = t0 - 1U;
    bool ok;
    while (!(ok = fpga_read(0x4E) == 1) && board_millis() - t0 < DEEP_TIMEOUT_MS) {
        if (board_millis() != poked) {
            poked = board_millis();
            fpga_write(0x11, 1);
        }
        board_watchdog_feed();
        scope_relay_poll();
        idle();
    }
    *waited = board_millis() - t0;
    return ok;
#else
    return wait_flag(0x4E, waited);
#endif
}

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
        idle();
    }
}

int deep_read(int ch, int8_t *dst, unsigned n) {
    struct scope_window w;
    scope_window(&w);
    if (n > w.len) n = w.len;
    if (n > DEEP_LEN) n = DEEP_LEN;
    uint8_t src = ch == 2 ? 0x4C : 0x4B;
    bool ok = false;
    const char *what = "4E";
    info.ready_wait_ms = 0;
    info.start_us = stamp();  // before deep_hold(): its wait for 3E counts
    wait_fresh();
    // Stopped while reading: a capture finishing mid-read reset the window after the first block, and the
    // rest came at the screen's step (edges 25x too close, 2026-11-29). Nested in deep_hold() it is a no-op.
    bool held = deep_hold();

    fpga_write(0x39, 1);  // deep-read mode
    bool mode_ok = wait_mode(&info.mode_wait_ms);
    info.ready_us = stamp();
    if (mode_ok) {
        what = "3B";
        wr32(0x22, 0);  // window: no shift, from sample 0, one sample per value, the whole record
        wr32(0x1C, 0);
        wr32(0x1E, 1);
        wr32(0x20, w.len);
        fpga_write(0x25, 1);
        if (scope_redraw_needed()) fpga_write(0x11, 1);
        fpga_write(0x3A, 1);
        ok = wait_flag(0x3B, &info.ready_wait_ms);
    }
    if (ok) {
        // The first two reads aren't samples; every later read is the next one, so stock's two discards
        // per block of 600 drop 2 samples each (loopback, 2026-11-30). Blocks only pace the watchdog.
        (void)fpga_read(src);
        (void)fpga_read(src);
        for (unsigned done = 0; done < n;) {
            unsigned k = n - done < DEEP_BLOCK ? n - done : DEEP_BLOCK;
            for (unsigned i = 0; i < k; i++) dst[done + i] = (int8_t)(uint8_t)fpga_read(src);
            done += k;
            board_watchdog_feed();
        }
    }
    info.done_us = stamp();
    fpga_write(0x39, 0);
    fpga_write(0x4D, 1);
    scope_deep_restore();
    deep_resume(held);
    if (!ok) {
        info.timeouts++;
        log_printf("deep read CH%d: %s not 1 after %lu ms", ch, what,
                   (unsigned long)(what[1] == 'B' ? info.ready_wait_ms : info.mode_wait_ms));
        return -1;
    }
    info.reads++;
    return (int)n;
}

// Stop's and Run's writes as a pause: the screen and the status keep reading running (scope_pause)
bool deep_hold(void) {
    info.stopped_for_pair = scope_pause(true);
    if (!info.stopped_for_pair) return false;
    uint32_t waited;
    if (!wait_flag(0x3E, &waited)) log_printf("deep hold: 3E not 1 after %lu ms", (unsigned long)waited);
    return true;
}

void deep_resume(bool was_running) {
    if (was_running) scope_pause(false);
}
