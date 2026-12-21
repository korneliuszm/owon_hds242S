#include "autouart_app.h"
#include "decode_scpi.h"
#include "deepread.h"
#include "scope.h"
#include "dlog_app.h"
#include "usb.h"

// Only differential decode needs the second record. No deep_buffer lease survives a main-loop pass.
static union {
    int8_t raw[DEEP_LEN];
    struct au_work work;
} storage;
_Static_assert(sizeof(struct au_work) <= DEEP_LEN, "Auto UART workspace");
int8_t *au_second_record(void) {
    return storage.raw;
}
static struct au_session session;
static struct scope_info initial;
static struct scope_channel channel;
static uint32_t reads, started;
static unsigned sequence;
static uint8_t agreement[AU_KEEP];

bool au_active(void) {
    return session.state == AU_ACQUIRE || session.state == AU_SCAN || session.state == AU_READY;
}
void au_cancel(void) {
    session = (struct au_session){0};
}
static void fail(const char *why) {
    session.state = AU_ERROR;
    session.result.count = 0;
    session.result.reason = why;
}
void au_invalidate(void) {
    if (au_active()) fail("Result expired");
}

static bool current(void) {
    struct scope_info si;
    struct scope_channel c;
    scope_info(&si);
    scope_channel(session.ch, &c);
    return reads == deep_stats()->reads && si.running == initial.running && si.stops == initial.stops &&
           si.setup_ms == initial.setup_ms && si.timebase == initial.timebase && c.pos == channel.pos &&
           c.probe == channel.probe && c.rec_range == channel.rec_range && c.input == channel.input &&
           c.on == channel.on && c.range == channel.range && c.bwl == channel.bwl;
}
const struct au_session *au_status(void) {
    if (au_active() && !current()) au_invalidate();
    return &session;
}

static bool busy(void) {
    return dlog_app_on() || usb_tx_busy() || !decode_scpi_ready() || scope_relay_pulsing();
}
bool au_start(bool deep) {
    if (busy() || session.state == AU_SCAN || session.state == AU_ACQUIRE) return false;
    if (++sequence > 0x7fffffffU) sequence = 1;
    session = (struct au_session){.state = AU_ACQUIRE, .id = sequence, .deep = deep, .ch = au_source()};
    scope_info(&initial);
    scope_channel(session.ch, &channel);
    if (!channel.on) {
        fail("Channel disabled");
        return true;
    }
    session.offset = channel.pos;
    session.uncertain = channel.input != SCOPE_IN_DC || !channel.probe;
    reads = deep_stats()->reads;
    return true;
}
bool au_apply(unsigned id, unsigned index) {
    if (au_status()->state != AU_READY || session.id != id || !index || index > session.result.count || busy())
        return false;
    struct au_match m = session.result.best[index - 1];
    unsigned ch = session.ch;
    au_cancel();
    decode_apply_uart(ch, &m);
    return true;
}

static void finish(void) {
    struct au_result *r = &session.result;
    if (session.records > 1) {
        for (unsigned i = 0; i < r->count; i++) {
            struct au_match m = r->best[i];
            m.score = (95 * m.score + 500 * agreement[i] / (session.records - 1) + 50) / 100;
            unsigned j = i;
            while (j && r->best[j - 1].score < m.score) {
                r->best[j] = r->best[j - 1];
                j--;
            }
            r->best[j] = m;
        }
        while (r->count && r->best[r->count - 1].score < 75) r->count--;
        if (!r->count) {
            fail("Unstable signal");
            return;
        }
        r->multiple = r->count > 1 && r->best[0].score - r->best[1].score <= 2;
    }
    session.state = AU_READY;
}

void au_poll(uint32_t now) {
    if (!au_active()) return;
    if (dlog_app_on()) {
        fail("Busy");
        return;
    }
    if (au_status()->state == AU_READY || session.state == AU_ERROR) return;
    struct au_result *r = &session.result;
    if (session.state == AU_ACQUIRE) {
        if (!session.records) started = now;
        if (session.records && now - started >= 5000) {
            finish();
            return;
        }
        if (busy()) {
            if (session.records) finish();
            else
                fail("Busy");
            return;
        }
        struct scope_window win;
        scope_window(&win);
        if (win.rate_hz <= 0 || win.roll || DEEP_LEN / win.rate_hz > .35) {
            fail("Shorten timebase");
            return;
        }
        int8_t *raw = deep_buffer();
        int n = deep_read(session.ch, raw, DEEP_LEN);
        // Resuming our own hold reprograms the FPGA and updates setup_ms.
        scope_info(&initial);
        scope_channel(session.ch, &channel);
        session.volts = (float)scope_range_mv(channel.rec_range) * channel.probe / 25000.f;
        reads = deep_stats()->reads;
        if (n <= 0) {
            if (session.records) finish();
            else
                fail("Timeout");
            return;
        }
        if (!session.records) {
            au_begin(&storage.work, r, raw, (unsigned)n, (float)win.rate_hz, session.deep);
            session.records = 1;
            session.state = AU_SCAN;
            for (unsigned i = 0; i < AU_KEEP; i++)
                agreement[i] = 0;
            return;
        }
        // Verify the first record's shortlist on independent records. Preserve its preview.
        struct dig_level lv;
        if (!dig_levels(raw, n, &lv)) {
            finish();
            return;
        }
        for (unsigned i = 0; i < r->count; i++) {
            struct au_match *m = &r->best[i];
            uint8_t *bits = storage.work.bits[0];
            dig_threshold(raw, n, &lv, m->inv, bits);
            struct uart_trial_stats s;
            uart_trial(&(struct dig){bits, (unsigned)n}, r->fs / m->baud, &m->fmt, &s);
            agreement[i] += s.valid >= 3 && s.valid == s.full;
        }
        if (++session.records == 3) finish();
        return;
    }
    if (au_step(&storage.work, r)) return;
    if (!r->count) fail(r->reason);
    else if (session.deep && initial.running)
        session.state = AU_ACQUIRE;
    else
        finish();
}

int au_scpi_set(const scpi_req_t *req) {
    if (req->ctx == (void *)1) {
        if (*req->params) return SCPI_ERR_PARAM_NOT_ALLOWED;
        au_cancel();
        return SCPI_OK;
    }
    if (req->ctx) {
        const char *p = req->params;
        char tok[20];
        long id, index;
        if (!scpi_param_next(&p, tok, sizeof tok) || !scpi_param_long(tok, &id) || id <= 0 || id > 0x7fffffff ||
            !scpi_param_next(&p, tok, sizeof tok) || !scpi_param_long(tok, &index) || *p || index < 1 || index > AU_KEEP)
            return -222;
        if (session.id == (unsigned)id && session.state == AU_READY && index > (long)session.result.count) return -222;
        return au_apply(id, index) ? SCPI_OK : -221;
    }
    static const char *const modes[] = {"QUICK", "DEEP", NULL};
    int mode = scpi_param_choice(req->params, modes);
    if (mode < 0) return SCPI_ERR_ILLEGAL_VALUE;
    return au_start(mode) ? SCPI_OK : -221;
}

static void field(scpi_out_t *out, long value) {
    scpi_out_str(out, ",");
    scpi_out_int(out, value);
}
int au_scpi_query(const scpi_req_t *req, scpi_out_t *out) {
    const struct au_session *a = au_status();
    const struct au_result *r = &a->result;
    if (!req->ctx) {
        static const char *const states[] = {"IDLE", "ACQUIRE", "SCAN", "READY", "ERROR"};
        scpi_out_str(out, states[a->state]);
        field(out, a->id);
        field(out, a->state == AU_READY ? r->count : 0);
        scpi_out_str(out, ",");
        scpi_out_str(out, r->reason ? r->reason : r->multiple ? "Multiple matches" : "");
        return SCPI_OK;
    }
    if (a->state != AU_READY) return -230;
    long idx;
    if (!scpi_param_long(req->params, &idx) || idx < 1 || idx > (long)r->count) return -222;
    const struct au_match *m = r->best + idx - 1;
    const struct uart_trial_stats *s = &m->stats;
    if (req->ctx == (void *)3) {
        const char *hex = "0123456789ABCDEF";
        for (unsigned i = 0; i < s->full && i < sizeof s->bytes; i++) {
            char pair[] = {hex[s->bytes[i] >> 4], hex[s->bytes[i] & 15], 0};
            scpi_out_str(out, pair);
        }
    } else if (req->ctx == (void *)2) {
        scpi_out_int(out, s->valid);
        field(out, s->full);
        field(out, s->parity);
        field(out, s->framing);
        field(out, s->cut);
        field(out, a->records);
        field(out, r->limited);
        field(out, a->uncertain);
        scpi_out_str(out, ",");
        scpi_out_sci(out, (double)r->fs, 7);
        int levels[] = {r->level.low, r->level.high, (r->level.lo + r->level.hi) / 2};
        for (int i = 0; i < 3; i++) {
            scpi_out_str(out, ",");
            scpi_out_sci(out, (double)((levels[i] - a->offset) * a->volts), 5);
        }
    } else {
        scpi_out_int(out, m->baud);
        field(out, m->measured);
        field(out, m->fmt.bits);
        scpi_out_str(out, m->fmt.parity == 0 ? ",NONE" : m->fmt.parity == 1 ? ",ODD" : ",EVEN");
        field(out, m->fmt.stop);
        scpi_out_str(out, m->inv ? ",INV" : ",NORM");
        field(out, m->score);
        field(out, m->custom);
        field(out, a->ch);
    }
    return SCPI_OK;
}
