#include "gateware_scpi.h"

#include <string.h>

#include "crc32.h"
#include "deepread.h"
#include "fpgaflash.h"
#include "gwauto.h"
#include "gwinstall.h"
#include "gwstore.h"
#include "scpi.h"

#define READ_MAX 2048U  // a READ? block, built in the record buffer

static const struct gw_hw *gw;
static int reload = -1;

static void out_hex(scpi_out_t *out, uint32_t v, int digits) {
    char t[9];
    for (int i = 0; i < digits; i++) t[i] = "0123456789ABCDEF"[v >> 4 * (digits - 1 - i) & 15U];
    t[digits] = '\0';
    scpi_out_str(out, t);
}

static bool number(const char **p, uint32_t *v) {
    char tok[16];
    long n;
    if (!scpi_param_next(p, tok, sizeof tok) || !scpi_param_long(tok, &n) || n < 0) return false;
    *v = (uint32_t)n;
    return true;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static bool hex32(const char **p, uint32_t *v) {  // 8 digits, as zlib.crc32's %08X
    char tok[12];
    if (!scpi_param_next(p, tok, sizeof tok) || strlen(tok) != 8) return false;
    *v = 0;
    for (int i = 0; i < 8; i++) {
        int d = hexval(tok[i]);
        if (d < 0) return false;
        *v = *v << 4 | (uint32_t)d;
    }
    return true;
}

static bool at_end(const char *p) { return *p == '\0'; }

// INFO?: "<jedec>,<running>,<primary>,<golden>,<slot length>,<bytes a PUT? takes>"
static int q_info(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    static const char *const names[] = {"none", "stock", "freehds"};
    out_hex(out, ff_jedec(), 6);
    scpi_out_str(out, ",");
    scpi_out_str(out, names[gw->running()]);
    static const uint32_t v[] = {FF_PRIMARY, FF_GOLDEN, FF_SLOT, FF_PUT_MAX};
    for (unsigned i = 0; i < 4U; i++) {
        scpi_out_str(out, ",");
        scpi_out_int(out, (long)v[i]);
    }
    return SCPI_OK;
}

// STATe?: "<state>,<job>,<done>,<total>,<crc>,<next offset>,<why it failed, or ->"
static int q_state(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    static const char *const states[] = {"idle", "busy", "receiving", "done", "failed"};
    static const char *const jobs[] = {"none", "crc", "keep", "restore", "write"};
    struct ff_status st;
    ff_status(&st);
    scpi_out_str(out, states[st.state]);
    scpi_out_str(out, ",");
    scpi_out_str(out, jobs[st.job]);
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)st.done);
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)st.total);
    scpi_out_str(out, ",");
    out_hex(out, st.crc, 8);
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)st.next);
    scpi_out_str(out, ",");
    scpi_out_str(out, st.why ? st.why : "-");
    return SCPI_OK;
}

static int s_crc(const scpi_req_t *req) {
    const char *p = req->params;
    uint32_t addr, len;
    if (!number(&p, &addr) || !number(&p, &len) || !at_end(p)) return SCPI_ERR_ILLEGAL_VALUE;
    return !gwi_active() && ff_crc(addr, len) ? SCPI_OK : SCPI_ERR_EXEC;
}

static int q_read(const scpi_req_t *req, scpi_out_t *out) {
    const char *p = req->params;
    uint32_t addr, n;
    if (!number(&p, &addr) || !number(&p, &n) || !at_end(p) || n == 0 || n > READ_MAX) return SCPI_ERR_ILLEGAL_VALUE;
    uint8_t *b = (uint8_t *)deep_buffer();
    if (!ff_read(addr, b, n)) return SCPI_ERR_EXEC;
    scpi_out_block(out, b, n);
    return SCPI_OK;
}

static bool may_write(void) { return gw->power_ok() && !gwi_active(); }  // an install owns the flash between its jobs too

// A host wrote the FPGA's flash itself: the automatic install leaves that alone from now on (gwauto.h)
static int held(bool taken) {
    if (taken) (void)gwauto_hold(true);  // before ff_poll writes anything
    return taken ? SCPI_OK : SCPI_ERR_EXEC;
}

static int s_keep(const scpi_req_t *req) {
    const char *p = req->params;
    uint32_t crc;
    if (!hex32(&p, &crc) || !at_end(p)) return SCPI_ERR_ILLEGAL_VALUE;
    return held(may_write() && ff_keep(crc));
}

static int s_restore(const scpi_req_t *req) {
    const char *p = req->params;
    uint32_t crc;
    if (!hex32(&p, &crc) || !at_end(p)) return SCPI_ERR_ILLEGAL_VALUE;
    return held(may_write() && ff_restore(crc));
}

static int s_begin(const scpi_req_t *req) {
    const char *p = req->params;
    uint32_t len, crc, golden;
    if (!number(&p, &len) || !hex32(&p, &crc) || !hex32(&p, &golden) || !at_end(p)) return SCPI_ERR_ILLEGAL_VALUE;
    return held(may_write() && ff_begin(len, crc, golden));
}

static int b64val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
}

_Static_assert(FF_PUT_MAX == GWS_PUT_MAX, "one line form for both");

// <offset>,<base64 without '='>,<crc32 of the bytes> into D (FF_PUT_MAX); false: a damaged line
static bool piece(const char *p, uint32_t *off, uint8_t *d, size_t *len) {
    uint32_t want, acc = 0;
    size_t n = 0;
    unsigned bits = 0;
    bool ok = number(&p, off);
    for (; ok && *p && *p != ','; p++) {
        int v = b64val(*p);
        acc = acc << 6 | (uint32_t)v;
        bits += 6U;
        ok = v >= 0;
        if (bits >= 8U) {
            bits -= 8U;
            if (n == FF_PUT_MAX) ok = false;
            else d[n++] = (uint8_t)(acc >> bits);
        }
    }
    *len = n;
    return ok && *p++ == ',' && hex32(&p, &want) && at_end(p) && crc32(0, d, n) == want;
}

// PUT? <piece>: the reply is the offset wanted next, the same one again when the line was damaged or out of order; "error"
// once the job is over
static int q_put(const scpi_req_t *req, scpi_out_t *out) {
    struct ff_status st;
    uint8_t d[FF_PUT_MAX];
    uint32_t off;
    size_t n;
    ff_status(&st);
    if (st.state != FF_RECEIVING || gwi_active()) return SCPI_ERR_EXEC;
    if (piece(req->params, &off, d, &n)) ff_put(off, d, n);
    ff_status(&st);
    if (st.state != FF_RECEIVING) return SCPI_ERR_EXEC;  // the flash didn't take it
    scpi_out_int(out, (long)st.next);
    return SCPI_OK;
}

static int s_end(const scpi_req_t *req) {
    (void)req;
    return !gwi_active() && ff_end() ? SCPI_OK : SCPI_ERR_EXEC;
}

static int q_map(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (ff_active() || gwi_active() || gw->running() != GW_NONE) return SCPI_ERR_EXEC;  // to other gateware the codes are register writes
    uint8_t *b = (uint8_t *)deep_buffer();
    size_t n = gw->map(b, DEEP_REPLY_CAP);
    if (!n) return SCPI_ERR_EXEC;
    scpi_out_block(out, b, n);
    return SCPI_OK;
}

// The FPGA loads the image again and the firmware starts over. Stock's gateware can't be told to: power off and on
static int s_reload(const scpi_req_t *req) {
    static const char *const which[] = {"PRIMary", "GOLDen", NULL};
    int i = scpi_param_choice(req->params, which);
    if (i < 0) return SCPI_ERR_ILLEGAL_VALUE;
    if (ff_active() || gwi_active() || gw->running() == GW_STOCK) return SCPI_ERR_EXEC;
    reload = (int)((i ? FF_GOLDEN : FF_PRIMARY) >> 16);
    return SCPI_OK;
}

enum gw_running gateware_which(void) { return gw->running(); }

bool gateware_ask_reload(void) {
    if (ff_active() || gwi_active() || gw->running() == GW_STOCK) return false;
    reload = (int)(FF_PRIMARY >> 16);
    return true;
}

// --- the image in the data flash (gwstore.h) and its install (gwinstall.h) ---

// STORe:BEGin <length>,<CRC>,<BUILD>,<VERSION>
static int s_store_begin(const scpi_req_t *req) {
    const char *p = req->params;
    struct gws_info i;
    if (!number(&p, &i.len) || !hex32(&p, &i.crc) || !hex32(&p, &i.build) || !number(&p, &i.version) || !at_end(p)) {
        return SCPI_ERR_ILLEGAL_VALUE;
    }
    return !gwi_active() && gws_begin(&i) ? SCPI_OK : SCPI_ERR_EXEC;
}

// STORe:PUT <piece>, without a reply, several back to back; the next PUT? tells what arrived
static int s_store_put(const scpi_req_t *req) {
    uint8_t d[GWS_PUT_MAX];
    uint32_t off;
    size_t n;
    if (piece(req->params, &off, d, &n)) gws_put(off, d, n);
    return SCPI_OK;
}

// STORe:PUT? [<piece>]: the bytes received in order; "error" once the transfer is over
static int q_store_put(const scpi_req_t *req, scpi_out_t *out) {
    struct gws_status st;
    s_store_put(req);
    gws_status(&st);
    if (st.state != GWS_RECEIVING) return SCPI_ERR_EXEC;
    scpi_out_int(out, (long)st.next);
    return SCPI_OK;
}

static int s_store_end(const scpi_req_t *req) {
    (void)req;
    return gws_end() ? SCPI_OK : SCPI_ERR_EXEC;
}

// STORe:STATe?: "<state>,<done>,<total>,<next offset>,<why it failed, or ->"
static int q_store_state(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    static const char *const states[] = {"idle", "busy", "receiving", "done", "failed"};
    struct gws_status st;
    gws_status(&st);
    scpi_out_str(out, states[st.state]);
    const uint32_t v[] = {st.done, st.total, st.next};
    for (unsigned i = 0; i < 3U; i++) {
        scpi_out_str(out, ",");
        scpi_out_int(out, (long)v[i]);
    }
    scpi_out_str(out, ",");
    scpi_out_str(out, st.why ? st.why : "-");
    return SCPI_OK;
}

// STORe?: "<length>,<CRC>,<BUILD>,<VERSION>", or "none"
static int q_store(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct gws_info i;
    if (!gws_info(&i)) {
        scpi_out_str(out, "none");
        return SCPI_OK;
    }
    scpi_out_int(out, (long)i.len);
    scpi_out_str(out, ",");
    out_hex(out, i.crc, 8);
    scpi_out_str(out, ",");
    out_hex(out, i.build, 8);
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)i.version);
    return SCPI_OK;
}

static const char *const targets[] = {"STOCk", "FREEhds", NULL};  // enum gwi_target's order

static int s_install(const scpi_req_t *req) {
    int t = scpi_param_choice(req->params, targets);
    if (t < 0) return SCPI_ERR_ILLEGAL_VALUE;
    return gwauto_start((enum gwi_target)t) ? SCPI_ERR_EXEC : SCPI_OK;
}

// INSTall?: "<idle|busy|done|failed>,<stock|freehds>,<percent>,<message, or why it can't start now, or ->"
static int q_install(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    static const char *const states[] = {"idle", "busy", "done", "failed"};
    struct gwi_status st;
    gwi_status(&st);
    const char *why = st.msg[0] ? st.msg : gwi_active() ? NULL : gw->blocked();
    scpi_out_str(out, states[st.state]);
    scpi_out_str(out, st.target == GWI_FREEHDS ? ",freehds," : ",stock,");
    scpi_out_int(out, st.permille / 10);
    scpi_out_str(out, ",");
    scpi_out_str(out, why ? why : "-");
    return SCPI_OK;
}

static int s_auto(const scpi_req_t *req) {
    bool on;
    if (!scpi_param_bool(req->params, &on)) return SCPI_ERR_ILLEGAL_VALUE;
    return gwauto_hold(!on) ? SCPI_OK : SCPI_ERR_EXEC;
}

// AUTO?: "<1|0>,<what it waits for or ended with, or ->"
static int q_auto(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, gwauto_held() ? "0," : "1,");
    scpi_out_str(out, gwauto_text()[0] ? gwauto_text() : "-");
    return SCPI_OK;
}

int gateware_take_reload(void) {
    if (ff_active() || gwi_active() || gws_active()) return -1;  // begun since it was asked for: it waits
    int r = reload;
    reload = -1;
    return r;
}

static const scpi_cmd_t cmds[] = {
    {":SYSTem:GATEware:INFO", NULL, q_info, NULL},
    {":SYSTem:GATEware:STATe", NULL, q_state, NULL},
    {":SYSTem:GATEware:CRC", s_crc, NULL, NULL},
    {":SYSTem:GATEware:READ", NULL, q_read, NULL},
    {":SYSTem:GATEware:KEEP", s_keep, NULL, NULL},
    {":SYSTem:GATEware:REStore", s_restore, NULL, NULL},
    {":SYSTem:GATEware:BEGin", s_begin, NULL, NULL},
    {":SYSTem:GATEware:PUT", NULL, q_put, NULL},
    {":SYSTem:GATEware:END", s_end, NULL, NULL},
    {":SYSTem:GATEware:MAP", NULL, q_map, NULL},
    {":SYSTem:GATEware:RELoad", s_reload, NULL, NULL},
    {":SYSTem:GATEware:STORe:BEGin", s_store_begin, NULL, NULL},
    {":SYSTem:GATEware:STORe:PUT", s_store_put, q_store_put, NULL},
    {":SYSTem:GATEware:STORe:END", s_store_end, NULL, NULL},
    {":SYSTem:GATEware:STORe:STATe", NULL, q_store_state, NULL},
    {":SYSTem:GATEware:STORe", NULL, q_store, NULL},
    {":SYSTem:GATEware:INSTall", s_install, q_install, NULL},
    {":SYSTem:GATEware:AUTO", s_auto, q_auto, NULL},
};

void gateware_scpi_register(const struct gw_hw *hw) {
    gw = hw;
    SCPI_REGISTER(cmds);
}
