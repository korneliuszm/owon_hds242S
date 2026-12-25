#include "fft_app.h"

#include <string.h>

#include "board.h"
#include "decode_scpi.h"
#include "deepread.h"
#include "fft.h"
#include "genwave.h"
#include "keys.h"
#include "res.h"
#include "scope.h"
#include "scope_keys.h"
#include "usb.h"

#define FFT_MS 400U
#define FROM_BOOT_MS 4000U       // as the decode captures: no record read in the first seconds
#define RECORD_MAX_MS 350U       // a longer record is not read (deepread.c wait; as decode_scpi.c DECODE_RECORD_MAX_MS)
#define PLOT_DB 70.0f            // the plot's span, 7 divisions of 10 dB

#ifdef __arm__
#define UPPER_RAM __attribute__((section(".fftram")))  // 0x20010000 up: the part of the chip's 96 KB the image is not linked into
#else
#define UPPER_RAM
#endif

static struct {
    float work[FFT_WORK_LEN];
    float tw[FFT_TABLE_LEN];
    float colp[FFT_COLS];     // V^2 rms at each column's strongest bin
    uint16_t colk[FFT_COLS];  // that bin
} ram UPPER_RAM;
static uint8_t heights[FFT_COLS];

static const int8_t REF_DB[] = {40, 30, 20, 10, 0, -10, -20, -30, -40};
static const float RANGE_V[] = {10, 5, 2, 1, 0.5f, 0.2f, 0.1f, 0.05f, 0.02f, 0.01f, 0.005f, 0.002f, 0.001f};

static struct {
    bool on, db, manual;
    uint8_t src, win, pts, ref, range;
    uint16_t cur;
} cfg = {false, true, false, 0, FFT_HANN, 2, 0, 0, 150};

static struct {
    enum fft_state state;
    uint8_t ch;
    uint16_t n;
    float rate, kv2;  // kv2: V^2 (rms, as a sine) per count^2 of the record
    float peak_hz, peak_db, peak_p;
    bool peak_ok, have;  // have: ram.work holds a transform
} res;

static uint32_t rev, last, gap = FFT_MS, last_stops = 0xFFFFFFFFU;
static bool dirty = true, tw_ready;

int fft_app_get(enum fft_field f) {
    switch (f) {
    case FFT_F_SHOW: return cfg.on;
    case FFT_F_SOURCE: return cfg.src;
    case FFT_F_WINDOW: return cfg.win;
    case FFT_F_POINTS: return cfg.pts;
    case FFT_F_UNIT: return !cfg.db;
    case FFT_F_REF: return cfg.ref;
    case FFT_F_RANGE: return cfg.range;
    case FFT_F_MARKER: return cfg.manual;
    default: return 0;
    }
}

static void redo(void) { dirty = true; }

void fft_app_set(enum fft_field f, int v) {
    switch (f) {
    case FFT_F_SHOW: cfg.on = v != 0; redo(); break;
    case FFT_F_SOURCE: if (v == 0 || v == 1) cfg.src = (uint8_t)v, redo(); break;
    case FFT_F_WINDOW: if (v >= 0 && v < FFT_WINDOWS) cfg.win = (uint8_t)v, redo(); break;
    case FFT_F_POINTS: if (v >= 0 && v <= 2) cfg.pts = (uint8_t)v, redo(); break;
    case FFT_F_UNIT: cfg.db = v == 0; break;
    case FFT_F_REF: if (v >= 0 && v <= 9) cfg.ref = (uint8_t)v; break;
    case FFT_F_RANGE: if (v >= 0 && v <= 13) cfg.range = (uint8_t)v; break;
    case FFT_F_MARKER: cfg.manual = v != 0; break;
    default: return;
    }
    rev++;
}

// ---- the spectrum as columns ----

static float dbv(float p_v2) { return fft_db(p_v2); }

static float top_value(float peak_v2) {  // the plot's top: dBV, or Vrms
    if (cfg.db) {
        if (cfg.ref) return (float)REF_DB[cfg.ref - 1U];
        // Auto: the peak's level rounded up to the next 10 dB, so the strongest line stands near the top
        float fs = res.kv2 * 127.0f * 127.0f;  // a full-scale sine is the ceiling
        float lv = peak_v2 > 1e-12f && peak_v2 < fs ? dbv(peak_v2) : dbv(fs);
        int k = (int)(lv / 10.0f);  // truncates toward zero: a ceiling for negatives
        if ((float)(k * 10) < lv) k++;
        float t = 10.0f * (float)k;
        if (t < lv + 1.0f) t += 10.0f;
        if (t > 40.0f) t = 40.0f;
        if (t < -40.0f) t = -40.0f;
        return t;
    }
    if (cfg.range) return RANGE_V[cfg.range - 1U];
    float a = fft_sqrt(peak_v2) * 1.05f;
    for (int i = (int)(sizeof RANGE_V / sizeof RANGE_V[0]) - 1; i >= 0; i--) {
        if (RANGE_V[i] >= a) return RANGE_V[i];
    }
    return RANGE_V[0];
}

static void columns(void) {
    unsigned m = res.n / 2U;
    float peak = 0;
    for (unsigned c = 0; c < FFT_COLS; c++) {
        unsigned lo = 1U + c * m / FFT_COLS, hi = 1U + (c + 1U) * m / FFT_COLS;
        if (hi <= lo) hi = lo + 1U;
        if (hi > m + 1U) hi = m + 1U, lo = lo < hi ? lo : hi - 1U;
        unsigned best = lo;
        for (unsigned k = lo + 1U; k < hi; k++) {
            if (fft_bin(ram.work, k) > fft_bin(ram.work, best)) best = k;
        }
        ram.colk[c] = (uint16_t)best;
        ram.colp[c] = fft_bin(ram.work, best) * res.kv2;
        if (ram.colp[c] > peak) peak = ram.colp[c];
    }
    // the peak, refined by the parabola through its neighbours
    unsigned pk = 2;
    for (unsigned k = 3; k + 1U < m; k++) {
        if (fft_bin(ram.work, k) > fft_bin(ram.work, pk)) pk = k;
    }
    res.peak_p = peak;
    res.peak_ok = m >= 4U && fft_bin(ram.work, pk) * res.kv2 > 1e-12f;
    if (res.peak_ok) {
        float d, lv = fft_peak_refine(ram.work, pk, &d);
        res.peak_hz = ((float)pk + d) * res.rate / (float)res.n;
        res.peak_db = lv + dbv(res.kv2);
    }
}

static void heights_now(void) {
    float top = top_value(res.peak_p);
    for (unsigned c = 0; c < FFT_COLS; c++) {
        float h;
        if (cfg.db) h = (dbv(ram.colp[c]) - (top - PLOT_DB)) * ((float)FFT_PLOT_H / PLOT_DB);
        else h = fft_sqrt(ram.colp[c]) / top * (float)FFT_PLOT_H;
        heights[c] = h <= 0 ? 0 : h >= (float)FFT_PLOT_H ? (uint8_t)FFT_PLOT_H : (uint8_t)(h + 0.5f);
    }
}

// ---- capture ----

static bool may_read(void) {
    // a USB reply may still be streaming out of the record buffer (decode_scpi.c checks the same)
    return board_millis() >= FROM_BOOT_MS && !usb_tx_busy() && decode_scpi_ready() && res_decode_may_run() && !scope_relay_pulsing();
}

static void capture(void) {
    struct scope_window w;
    scope_window(&w);
    struct scope_channel c;
    scope_channel(cfg.src + 1, &c);
    res.ch = (uint8_t)(cfg.src + 1U);
    res.have = false;
    if (!c.on) {
        res.state = FFT_CH_OFF;
        return;
    }
    if (w.rate_hz <= 0 || w.roll || (double)(w.len < DEEP_LEN ? w.len : DEEP_LEN) * 1000.0 / w.rate_hz > (double)RECORD_MAX_MS) {
        res.state = FFT_SLOW;
        return;
    }
    unsigned n = 1024U << cfg.pts;
    while (n > w.len || n > DEEP_LEN) n >>= 1;
    if (n < 256U) {
        res.state = FFT_FAILED;
        return;
    }
    int8_t *buf = deep_buffer();
    if (deep_read(res.ch, buf, n) < (int)n) {
        res.state = FFT_FAILED;
        return;
    }
    if (!tw_ready) {
        fft_table(ram.tw);
        tw_ready = true;
    }
    c.range = c.rec_range;  // the record's V/div
    float kv = (float)sk_tip_uv(&c) / 25e6f;  // V per count at the probe tip
    res.kv2 = kv * kv * 0.5f;                    // rms of a sine of amplitude A counts is A kv / sqrt 2
    res.n = (uint16_t)n;
    res.rate = (float)w.rate_hz;
    if (fft_run(buf, n, (enum fft_window)cfg.win, ram.work, ram.tw) == 0.0f) {
        res.state = FFT_FAILED;
        return;
    }
    res.state = FFT_OK;
    res.have = true;
    columns();
}

void fft_app_poll(uint32_t now) {
    if (!cfg.on) return;
    struct scope_info si;
    scope_info(&si);
    bool due = dirty || (si.running ? now - last >= gap : si.stops != last_stops);
    if (!due) return;
    if (!may_read()) {
        return;
    }
    uint32_t t0 = board_millis();
    capture();
    uint32_t took = board_millis() - t0;
    gap = FFT_MS > 3U * took ? FFT_MS : 3U * took;
    last = now ? now : 1;
    last_stops = si.stops;
    dirty = false;
    if (res.have) heights_now();
    rev++;
}

float *fft_app_lend(void) {
    res.have = false;
    res.state = FFT_NONE;
    dirty = true;
    return ram.work;
}

// ---- reading and keys ----

bool fft_app_key(int key, unsigned rep) {
    unsigned step = rep >= 12U ? 8U : rep >= 4U ? 3U : 1U;
    switch (key) {
    case KEY_LEFT: case KEY_RIGHT: {
        int c = (int)cfg.cur;
        if (!cfg.manual) {  // take the marker off the peak where it stands
            struct fft_info i;
            fft_app_info(&i);
            c = (int)i.cur;
            cfg.manual = true;
        }
        c += key == KEY_RIGHT ? (int)step : -(int)step;
        cfg.cur = (uint16_t)(c < 0 ? 0 : c >= (int)FFT_COLS ? (int)FFT_COLS - 1 : c);
        break;
    }
    case KEY_UP: case KEY_DOWN: {
        bool up = key == KEY_UP;  // Up: the top higher, the spectrum lower
        if (cfg.db) {
            int i = cfg.ref ? cfg.ref : 1;
            if (!cfg.ref) {  // from Auto: the list entry at the auto top
                float t = top_value(res.peak_p);
                for (i = 1; i < 9 && (float)REF_DB[i - 1] > t; i++) {
                }
                cfg.ref = (uint8_t)i;
            }
            i += up ? -1 : 1;
            cfg.ref = (uint8_t)(i < 1 ? 1 : i > 9 ? 9 : i);
        } else {
            int i = cfg.range ? cfg.range : 1;
            if (!cfg.range) {
                float t = top_value(res.peak_p);
                for (i = 1; i < 13 && RANGE_V[i - 1] > t; i++) {
                }
            }
            i += up ? -1 : 1;
            cfg.range = (uint8_t)(i < 1 ? 1 : i > 13 ? 13 : i);
        }
        break;
    }
    default: return false;
    }
    if (res.have) heights_now();
    rev++;
    return true;
}

void fft_app_info(struct fft_info *i) {
    memset(i, 0, sizeof *i);
    i->state = cfg.on ? res.state : FFT_NONE;
    i->ch = res.ch ? res.ch : (uint8_t)(cfg.src + 1U);
    i->win = cfg.win;
    i->n = res.n;
    i->db = cfg.db;
    i->rate_hz = res.rate;
    i->h = heights;
    i->manual = cfg.manual;
    i->peak_ok = res.have && res.peak_ok;
    i->top_auto = cfg.db ? cfg.ref == 0 : cfg.range == 0;
    if (!res.have) return;
    i->peak_hz = res.peak_hz;
    i->peak_db = res.peak_db;
    i->peak_v = fft_sqrt(res.peak_p);
    if (i->peak_ok) {  // the refined level as volts
        i->peak_v = genwave_exp(res.peak_db * 0.115129255f);
    }
    i->top = top_value(res.peak_p);
    unsigned c = cfg.cur;
    if (!cfg.manual && i->peak_ok) {
        c = (unsigned)(res.peak_hz * (float)res.n / res.rate);  // the peak's bin
        unsigned m = res.n / 2U;
        c = c < 1U ? 0 : (c - 1U) * FFT_COLS / m;
        if (c >= FFT_COLS) c = FFT_COLS - 1U;
    }
    i->cur = (uint16_t)c;
    if (!cfg.manual && i->peak_ok) {
        i->cur_hz = res.peak_hz, i->cur_db = res.peak_db, i->cur_v = i->peak_v;
    } else {
        i->cur_hz = (float)ram.colk[c] * res.rate / (float)res.n;
        i->cur_db = dbv(ram.colp[c]);
        i->cur_v = fft_sqrt(ram.colp[c]);
    }
}

uint32_t fft_app_rev(void) { return rev; }
