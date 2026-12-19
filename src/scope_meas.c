// The scope's readings, split from scope.c (review section 3): the measurement registers with the period counter's
// history (ctrfilter.h), the screen readout handshake and the frequency from the screen (screenfreq.h)
#include "board.h"
#include "ctrfilter.h"
#include "fpga.h"
#include "log.h"
#include "scope.h"
#include "scope_priv.h"
#include "screenfreq.h"
#include "timebase.h"

#define SCR_FREQ_LAST_TB 8U  // 2 us/div: the screen holds a measurable period only up to about 3 MHz there
// Frames take microseconds up to there: a longer wait is a settling FPGA, and a query must stay inside the BLE
// bridge's 2 s (it waited 1 s after each change and lost the reply, 2026-12-02)
#define SCR_READOUT_MS 100U
static double screen_scan(int ch, int max, int min, int pos, int32_t *sq);

// The period counter's (periods, span): the reads of the last second at these settings, and enough of them (3) to
// take the group that agrees (ctrfilter.h). The pair flickers at fast timebases; a few ms apart the reads differ.
#define CTR_AGE_MS 1000U
#define CTR_MIN_READS 3U
#define CTR_GAP_MS 2U
static struct {
    int16_t per[CTR_HIST], span[CTR_HIST];
    uint32_t at[CTR_HIST], key;
    unsigned n;
} ctr[2];

static void ctr_push(int k, uint32_t now, int16_t per, int16_t span) {
    if (ctr[k].n == CTR_HIST) {
        for (unsigned i = 1; i < CTR_HIST; i++) {
            ctr[k].per[i - 1] = ctr[k].per[i];
            ctr[k].span[i - 1] = ctr[k].span[i];
            ctr[k].at[i - 1] = ctr[k].at[i];
        }
        ctr[k].n--;
    }
    unsigned i = ctr[k].n++;
    ctr[k].per[i] = per;
    ctr[k].span[i] = span;
    ctr[k].at[i] = now;
}

static void ctr_read(int k, const struct chan *c, int16_t *per, int16_t *span, uint8_t *reads, uint8_t *group) {
    uint32_t now = board_millis();
    uint32_t key = scope_priv_tb() | (uint32_t)c->range << 8 | (uint32_t)scope_priv_running() << 16 |
                   (uint32_t)scope_priv_two() << 17;
    unsigned keep = 0;  // forget what is old, or taken at other settings
    for (unsigned i = 0; i < ctr[k].n; i++) {
        if (ctr[k].key == key && now - ctr[k].at[i] <= CTR_AGE_MS) {
            ctr[k].per[keep] = ctr[k].per[i];
            ctr[k].span[keep] = ctr[k].span[i];
            ctr[k].at[keep++] = ctr[k].at[i];
        }
    }
    ctr[k].n = keep;
    ctr[k].key = key;
    for (;;) {
        ctr_push(k, now, (int16_t)fpga_read((uint8_t)(0xD4 + k)), (int16_t)fpga_read((uint8_t)(0xDE + k)));
        if (ctr[k].n >= CTR_MIN_READS) break;
        scope_priv_wait_ms(CTR_GAP_MS);
        now = board_millis();
    }
    unsigned g = 0, best = ctr_pick(ctr[k].per, ctr[k].span, ctr[k].n, &g);
    *per = ctr[k].per[best];
    *span = ctr[k].span[best];
    *reads = (uint8_t)ctr[k].n;
    *group = (uint8_t)g;
}

// Reads only; stock reads the same registers for :MEASurement (0803885C), the scaling is oscfmt.c's
void scope_measure(int ch, struct scope_meas *m) {
    const struct chan *c = scope_priv_chan(ch);
    int k = ch == 2 ? 1 : 0;
    struct acq a;
    scope_priv_acq(&a);
    m->on = c->on;
    m->max = (int16_t)fpga_read((uint8_t)(0x62 + 3 * k));
    m->min = (int16_t)fpga_read((uint8_t)(0x63 + 3 * k));
    m->vamp = fpga_read((uint8_t)(0xB0 + k));
    m->avg_sum = (int32_t)scope_priv_rd32((uint8_t)(0x68 + 2 * k));
    m->rms_sum = (int32_t)scope_priv_rd32((uint8_t)(0xF4 + 2 * k));
    ctr_read(k, c, &m->periods, &m->span, &m->ctr_reads, &m->ctr_group);
    // The gate counter counts the input itself at every timebase (2026-12-01: 25 MHz at 1 ms/div, 20 Hz at 1 us/div).
    // Stopped, it keeps counting the live input: the last running count goes with the frozen trace (measured 2026-12-01)
    static uint32_t held_cycles[2], held_ticks[2];
    if (scope_priv_running()) {
        held_cycles[k] = scope_priv_rd32((uint8_t)(0x41 + 2 * k));
        held_ticks[k] = scope_priv_rd32((uint8_t)(0x45 + 2 * k));
    }
    m->gate_cycles = held_cycles[k];
    m->gate_ticks = held_ticks[k];
    uint8_t w = ch == 2 ? 0xE9 : 0xE0;  // sum, count pairs: PWID, NWID, RTime, FTime
    m->pw_sum = (int16_t)fpga_read(w);
    m->pw_n = (int16_t)fpga_read((uint8_t)(w + 1));
    m->nw_sum = (int16_t)fpga_read((uint8_t)(w + 2));
    m->nw_n = (int16_t)fpga_read((uint8_t)(w + 3));
    m->rt_sum = (int16_t)fpga_read((uint8_t)(w + 4));
    m->rt_n = (int16_t)fpga_read((uint8_t)(w + 5));
    m->ft_sum = (int16_t)fpga_read((uint8_t)(w + 6));
    m->ft_n = (int16_t)fpga_read((uint8_t)(w + 7));
    m->pos = c->pos;
    m->mv = scope_priv_range_mv(scope_priv_rec_range(c)) * c->probe;  // the counts are the record's
    // The FPGA's span counts interpolated samples at 100 ns/div and faster: 20 ns showed 40 MHz as 8 (2026-11-30)
    m->rate_hz = 125e6 * a.mul / a.div * (a.step == 1 ? a.interp : 1U);
    m->values = (uint16_t)a.count;
    m->scr_hz = scope_priv_tb() <= SCR_FREQ_LAST_TB && !a.roll ? screen_scan(ch, m->max, m->min, c->pos, &m->rms_sum) : 0;
}

// Stock's readout handshake (fpga-registers.md, "Screen points"); its writes bypass the trace, which keeps setups
static bool readout_begin(int ch, uint8_t *src, uint32_t timeout_ms) {
    *src = ch == 2 ? 0x4C : 0x4B;
    fpga_write(0x3A, 1);
    if (!scope_priv_running() || scope_paused()) fpga_write(0x11, 1);  // stopped: the FPGA resamples the stored record
    uint32_t t0 = board_millis();
    bool ready;
    while (!(ready = fpga_read(0x3B) == 1) && board_millis() - t0 < timeout_ms) {
        board_watchdog_feed();
    }
    scope_priv_info()->readout_wait_ms = board_millis() - t0;
    if (!ready) {
        fpga_write(0x4D, 1);
        scope_priv_info()->readout_timeouts++;
        log_printf("readout CH%d: 3B not 1 after %lu ms", ch, scope_priv_info()->readout_wait_ms);
        return false;
    }
    (void)fpga_read(*src);  // stock discards the first value
    return true;
}

// At 100 ns/div and faster the FPGA gives 300 values, one per column, and the other 300 reads repeat them
// (2026-11-30): sent as (v, v) pairs the reply covers the screen once, as at every other timebase.
int scope_read_screen(int ch, int8_t *dst, unsigned n) {
    uint8_t src;
    if (!readout_begin(ch, &src, SCOPE_READOUT_TIMEOUT_MS)) return -1;
    struct acq a;
    scope_priv_acq(&a);
    if (a.count < SCOPE_SCREEN_POINTS) {
        for (unsigned i = 0; i < n / 2; i++) dst[2 * i] = dst[2 * i + 1] = (int8_t)(uint8_t)fpga_read(src);
    } else {
        for (unsigned i = 0; i < n; i++) dst[i] = (int8_t)(uint8_t)fpga_read(src);
    }
    fpga_write(0x4D, 1);
    scope_priv_info()->readouts++;
    return (int)n;
}

// The signal's frequency from the period the screen shows, 0 if it shows no period (screenfreq.h). Streams the
// readout, so it needs no buffer. At one value per column it also replaces *sq, the RMS sum: the FPGA's F4/F5 is
// wrong there (a 1.24 V RMS sine read 0.73 or 1.77 V by where it fell, 2026-12-02); 300 values, as oscfmt divides.
static double screen_scan(int ch, int max, int min, int pos, int32_t *sq) {
    struct sf f;
    sf_init(&f, max, min);
    struct acq a;
    scope_priv_acq(&a);
    bool single = a.count < SCOPE_SCREEN_POINTS;
    uint8_t src;
    if ((!f.ok && !single) || !readout_begin(ch, &src, SCR_READOUT_MS)) return 0;
    int32_t s = 0;
    for (unsigned c = 0; c < SCOPE_SCREEN_POINTS / 2; c++) {
        int v = (int8_t)(uint8_t)fpga_read(src);
        if (!single) v = (v + (int8_t)(uint8_t)fpga_read(src)) / 2;
        else s += (v - pos) * (v - pos);
        if (f.ok) sf_push(&f, v);
    }
    fpga_write(0x4D, 1);
    if (single) *sq = s;
    if (!f.ok) return 0;
    float cols;
    if (!sf_period(&f, single ? SF_MIN_COLS : SF_MIN_COLS_PAIRS, &cols)) return 0;
    return 1e12 / ((double)cols * (double)timebase_col_ps(scope_priv_tb()));
}
