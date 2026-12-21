#include "dlog_app.h"

#include <string.h>

#include "board.h"
#include "dataflash.h"
#include "decode_scpi.h"
#include "deepread.h"
#include "dlog.h"
#include "log.h"
#ifdef BOARD_HDS242S_V12
#include "mbdiag.h"
#else
#define mb_active() false
#endif
#include "scpi.h"

#define IDLE_MARGIN_US 4000U  // no flash work this close to the record's expected end: a program takes up to a few ms

static uint32_t expect_us;     // the last record's length: what a read waits for
static bool have_prev;
static uint64_t prev_end;      // the end of the last capture, in the log's time

static void idle(uint32_t waited_us) {
    if (dlog_running() && waited_us + IDLE_MARGIN_US < expect_us) dlog_poll(board_millis());
}

// The bytes of items A .. B-1 of a Modbus frame (the CRC item is two bytes, low first), and the frame's flags
static unsigned frame_bytes(const struct dec_item *it, unsigned a, unsigned b, bool modbus, uint8_t *d, unsigned *flags) {
    unsigned n = 0, f = 0;
    for (unsigned i = a; i < b; i++) {
        unsigned fl = it[i].flags;
        if (modbus && fl & DEC_F_STOP) {
            if (n + 2U <= 255U) {
                d[n++] = (uint8_t)it[i].value;
                d[n++] = (uint8_t)(it[i].value >> 8);
            }
            if (fl & DEC_F_PARITY) f |= DLOG_F_CRCBAD;
        } else {
            if (n < 255U) d[n++] = (uint8_t)it[i].value;
            if (fl & DEC_F_PARITY) f |= DLOG_F_PARITY;
        }
        if (fl & DEC_F_FRAMING) f |= DLOG_F_FRAMING;
        if (fl & DEC_F_GAP) f |= DLOG_F_GAP15;
    }
    *flags = f;
    return n;
}

static void tap(const struct decode_tap *c) {
    if (!c->running || !(c->rate_hz > 0)) return;
    bool logging = dlog_running();
    bool diag = false;
#ifdef BOARD_HDS242S_V12
    diag = mb_begin(c);
#endif
    if (!logging && !diag) return;
    float rate = (float)c->rate_hz, us_per = 1e6f / rate;
    uint64_t t_end = logging ? dlog_time(c->ready_us) : 0;
    uint64_t len = (uint64_t)((float)c->samples * us_per);
    uint64_t t0 = t_end > len ? t_end - len : 0U;
    expect_us = (uint32_t)len;
    if (logging) dlog_count_capture();

    bool byte_stream = c->proto == DECODE_MODBUS || c->proto == DECODE_UART || c->proto == DECODE_RS232 || c->proto == DECODE_RS485;
    unsigned framed = 0;
    if (byte_stream) {
        bool modbus = c->proto == DECODE_MODBUS;
        float chr = ((float)c->fmt.bits + 1.0f + (float)(c->fmt.parity != UART_PARITY_NONE) + (float)c->fmt.stop) *
                    (c->baud ? rate / (float)c->baud : 1.0f);
        float t35 = modbus && c->baud > 19200 ? 1750.0f * rate / 1e6f : 3.5f * chr;
        for (unsigned a = 0; a < c->n;) {
            unsigned b = a + 1U;
            while (b < c->n && (modbus ? !(c->item[b].flags & DEC_F_ADDR) : (float)(c->item[b].start - c->item[b - 1U].end) < t35)) b++;
            uint8_t d[256];
            unsigned fl, n = frame_bytes(c->item, a, b, modbus, d, &fl);
            const struct dec_item *last = &c->item[b - 1U];
            bool closed = modbus && last->flags & DEC_F_STOP;
            if (!closed && (float)(c->samples - 1U - last->end) < t35 && b == c->n) fl |= DLOG_F_CUT;
            else if (modbus && !closed) fl |= DLOG_F_SHORT;
            framed += n;
            uint32_t dur = (uint32_t)((float)(last->end - c->item[a].start + 1U) * us_per);
#ifdef BOARD_HDS242S_V12
            if (diag) {
                // Keep DLOG's legacy CRC flag intact. Diagnostics checks the CRC independently.
                unsigned flags = 0;
                if (fl & DLOG_F_SHORT) flags |= MB_SHORT;
                if (fl & DLOG_F_CUT) flags |= MB_CUT;
                if (fl & DLOG_F_PARITY) flags |= MB_PAR;
                if (fl & DLOG_F_FRAMING) flags |= MB_FRAME;
                if (fl & DLOG_F_GAP15) flags |= MB_GAP;
                if (closed && c->crc_detail) {
                    unsigned extra = c->crc_detail[b - 1];
                    if (extra & MB_CRC_PARITY) flags |= MB_PAR;
                    if (extra & MB_CRC_GAP) flags |= MB_GAP;
                }
                mb_accept(d, n, flags, c->item[a].start, last->end);
            }
#endif
            if (logging) dlog_frame(t0 + (uint64_t)((float)c->item[a].start * us_per), fl, dur, c->baud, d, n);
            a = b;
        }
    } else {
        for (unsigned i = 0; i < c->n; i++) {
            const struct dec_item *it = &c->item[i];
            dlog_item(t0 + (uint64_t)((float)it->start * us_per), c->proto, (uint32_t)((float)(it->end - it->start + 1U) * us_per),
                      it->value, it->flags);
        }
        framed = c->raw;
    }
    // The FPGA recorded nothing from the last capture's end to this record's start (and it read these bytes of frames that
    // began before the record, which no frame holds)
    unsigned lost = c->raw > framed ? c->raw - framed : 0U;
#ifdef BOARD_HDS242S_V12
    if (diag) mb_end(lost);
#endif
    if (!logging) return;
    if (have_prev) dlog_dead(prev_end, t0 > prev_end ? (uint32_t)(t0 - prev_end) : 0U, lost);
    have_prev = true;
    prev_end = t_end;
}

void dlog_app_init(void) {
    dlog_set_clock(df_now_us);
    dlog_init();
    deep_set_clock(df_now_us);
    deep_set_idle(idle);
    decode_set_tap(tap);
}

void dlog_app_poll(uint32_t now_ms) { dlog_poll(now_ms); }

bool dlog_app_on(void) { return dlog_running(); }

bool dlog_app_set(bool on, uint32_t now_ms) {
    if (!on) {
        dlog_stop();
        deep_set_fresh(mb_active());
        return true;
    }
    enum decode_proto p = decode_proto();
    if (p == DECODE_OFF) return false;
    struct uart_fmt f = {8, UART_PARITY_NONE, 1};
    decode_uart_format(&f);
    if (!dlog_start((uint8_t)p, (uint8_t)((f.bits - 5U) | f.parity << 2 | (f.stop - 1U) << 4), now_ms)) return false;
    have_prev = false;
    deep_set_fresh(true);
    log_printf("decode log: started (%u)", (unsigned)p);
    return true;
}

void dlog_app_text(char *out, size_t cap) {
    struct dlog_stats s;
    out[0] = 0;
    if (!dlog_running() || cap < 12) return;
    dlog_stats(&s);
    strcpy(out, "REC ");
    uint32_t v = s.frames + s.items;
    char t[11];
    unsigned k = 0;
    do t[k++] = (char)('0' + v % 10U), v /= 10U;
    while (v && k < sizeof t - 1U);
    size_t o = 4;
    while (k && o + 1U < cap) out[o++] = t[--k];
    out[o] = 0;
}

// --- SCPI ----------------------------------------------------------------------------------------------------

#define ERR_STATE -221
#define ERR_HARDWARE -241

static int s_state(const scpi_req_t *req) {
    bool on;
    if (!scpi_param_bool(req->params, &on)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    if (on && dlog_running()) return SCPI_OK;
    if (!dlog_app_set(on, board_millis())) return decode_proto() == DECODE_OFF ? ERR_STATE : ERR_HARDWARE;
    return SCPI_OK;
}

static int q_state(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, dlog_running());
    return SCPI_OK;
}

// DEC:LOG:STAT? -> running, session, frames, items, bytes, dead windows, dead us, records dropped, sectors, captures, end
// (0 none, 1 stopped, 2 full, 3 failed): of the running log, else of the last
static int q_status(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct dlog_stats s;
    struct dlog_view v[DLOG_VIEWS];
    unsigned n = dlog_list(v);
    dlog_stats(&s);
    long f[] = {dlog_running(), n ? v[n - 1U].session : 0, s.frames, s.items, s.bytes, s.windows, s.dead_us, s.dropped,
                s.sectors, s.captures, dlog_last_end()};
    for (unsigned i = 0; i < sizeof f / sizeof f[0]; i++) {
        if (i) scpi_out_bytes(out, ",", 1);
        scpi_out_int(out, f[i]);
    }
    return SCPI_OK;
}

// DEC:LOG:LIST? -> "session,start,sectors,first,protocol,format;..." oldest first (start: local seconds, 0 none)
static int q_list(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct dlog_view v[DLOG_VIEWS];
    unsigned n = dlog_list(v);
    if (!n) scpi_out_str(out, "NONE");
    for (unsigned i = 0; i < n; i++) {
        long f[] = {v[i].session, v[i].start, v[i].sectors, v[i].first, v[i].proto, v[i].fmt};
        if (i) scpi_out_bytes(out, ";", 1);
        for (unsigned k = 0; k < sizeof f / sizeof f[0]; k++) {
            if (k) scpi_out_bytes(out, ",", 1);
            scpi_out_int(out, f[k]);
        }
    }
    return SCPI_OK;
}

// DEC:LOG:SECT? session,k -> the sector as stored (4096 bytes, a block); dlog.h says how to read it
static int q_sector(const scpi_req_t *req, scpi_out_t *out) {
    const char *p = req->params;
    char tok[12];
    long session, k;
    if (!scpi_param_next(&p, tok, sizeof tok) || !scpi_param_long(tok, &session)) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_next(&p, tok, sizeof tok) || !scpi_param_long(tok, &k)) return SCPI_ERR_MISSING_PARAM;
    if (!decode_scpi_ready() || session < 1 || k < 0) return ERR_STATE;
    uint8_t *buf = (uint8_t *)deep_buffer();
    if (dlog_running()) dlog_flush();
    if (!dlog_read_sector((uint32_t)session, (uint32_t)k, buf)) return -222;
    scpi_out_block(out, buf, DF_SECTOR);
    return SCPI_OK;
}

static const scpi_cmd_t cmds[] = {
    {":DECode:LOG:STATe", s_state, q_state, NULL},
    {":DECode:LOG:STATus", NULL, q_status, NULL},
    {":DECode:LOG:LIST", NULL, q_list, NULL},
    {":DECode:LOG:SECTor", NULL, q_sector, NULL},
};

void dlog_app_register(void) { SCPI_REGISTER(cmds); }
