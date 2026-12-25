#include "sertrig.h"

#include <string.h>

#include "decode_scpi.h"
#include "hot.h"
#include "oscfmt.h"
#include "scope.h"
#include "scpi.h"

#define ERR_RANGE -222     // a value outside its range
#define ERR_HARDWARE -241  // the hardware has no such thing

FAST void sertrig_poll(void) {
    if (!scope_can_serial()) return;
    struct scope_trigger t;
    struct scope_serial_line l;
    scope_trigger(&t);
    decode_serial_line(&l, t.source);
    scope_set_serial_line(&l);  // nothing is written where it is the same
}

// ---- :SBUS1:UART:TRIGger:*, Keysight's names (4000X); OpenOSC has no UART trigger ----

enum { P_TYPE, P_QUAL, P_BASE };  // the settings that are a choice (ctx)

static const char *const types[] = {"RSTArt", "RSTOp", "RDATa", "PARityerror", "FRAMing", NULL};  // enum scope_serial_event
static const char *const type_replies[] = {"RSTA", "RSTO", "RDAT", "PAR", "FRAM"};
static const char *const quals[] = {"EQUal", "NOTequal", "GREaterthan", "LESSthan", NULL};        // enum scope_serial_qual
static const char *const qual_replies[] = {"EQU", "NOT", "GRE", "LESS"};
static const char *const bases[] = {"HEX", "ASCii", NULL};
static const char *const base_replies[] = {"HEX", "ASC"};
_Static_assert(sizeof type_replies / sizeof type_replies[0] == SCOPE_SE_COUNT, "a reply per event");
_Static_assert(sizeof qual_replies / sizeof qual_replies[0] == SCOPE_SQ_COUNT, "a reply per comparison");

static int only_bus(const scpi_req_t *req) { return req->suffix[0] == 1 ? SCPI_OK : SCPI_ERR_ILLEGAL_VALUE; }
static int store(const struct scope_serial *s) { return scope_set_serial(s) ? SCPI_OK : ERR_HARDWARE; }

static int s_pick(const scpi_req_t *req) {
    static const char *const *const words[] = {types, quals, bases};
    unsigned what = (unsigned)(uintptr_t)req->ctx;
    if (only_bus(req)) return only_bus(req);
    int c = scpi_param_choice(req->params, words[what]);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    struct scope_serial s;
    scope_serial(&s);
    if (what == P_TYPE) s.event = (uint8_t)c;
    else if (what == P_QUAL) s.qual = (uint8_t)c;
    else s.ascii = c == 1;
    return store(&s);
}

static int q_pick(const scpi_req_t *req, scpi_out_t *out) {
    unsigned what = (unsigned)(uintptr_t)req->ctx;
    if (only_bus(req)) return only_bus(req);
    struct scope_serial s;
    scope_serial(&s);
    scpi_out_str(out, what == P_TYPE   ? type_replies[s.event]
                      : what == P_QUAL ? qual_replies[s.qual]
                                       : base_replies[s.ascii]);
    return SCPI_OK;
}

// Keysight's names of the characters that don't print, NUL to US in order, then SP and DEL; HT is TAB's
static int char_named(const char *s, size_t n) {
    static const char names[] = "NUL SOH STX ETX EOT ENQ ACK BEL BS  HT  LF  VT  FF  CR  SO  SI  DLE DC1 DC2 DC3 DC4 NAK "
                                "SYN ETB CAN EM  SUB ESC FS  GS  RS  US  SP  DEL ";
    if (n < 2 || n > 3) return -1;
    for (int i = 0; names[4 * i]; i++) {
        size_t k = 0;
        while (k < n && (s[k] >= 'a' && s[k] <= 'z' ? s[k] - 32 : s[k]) == names[4 * i + (int)k]) k++;
        if (k == n && names[4 * i + (int)k] == ' ') return i == 33 ? 0x7F : i;
    }
    return -1;
}

// 0-255 in decimal, #Hnn or #Bnnnnnnnn, or a character in quotes, by its name where it has no sign ("CR")
static int s_data(const scpi_req_t *req) {
    if (only_bus(req)) return only_bus(req);
    const char *p = req->params;
    size_t n = strlen(p);
    long v = 0;
    if (!n) return SCPI_ERR_MISSING_PARAM;
    if (*p == '"' || *p == '\'') {
        if (n < 3 || p[n - 1] != *p) return SCPI_ERR_DATA_TYPE;
        v = n == 3 ? (uint8_t)p[1] : char_named(p + 1, n - 2);
        if (v < 0) return SCPI_ERR_ILLEGAL_VALUE;
    } else if (*p == '#') {
        unsigned bits = p[1] == 'H' || p[1] == 'h' ? 4U : p[1] == 'B' || p[1] == 'b' ? 1U : 0U;
        if (!bits || !p[2]) return SCPI_ERR_DATA_TYPE;
        for (p += 2; *p; p++) {
            char c = *p >= 'a' ? (char)(*p - 32) : *p;
            unsigned d = c >= '0' && c <= '9' ? (unsigned)(c - '0') : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A') + 10U : 99U;
            if (d >> bits) return SCPI_ERR_DATA_TYPE;
            v = v > 255 ? v : v << bits | (long)d;
        }
    } else if (!scpi_param_long(p, &v)) {
        return SCPI_ERR_DATA_TYPE;
    }
    if (v < 0 || v > 255) return ERR_RANGE;
    struct scope_serial s;
    scope_serial(&s);
    s.value = (uint8_t)v;
    return store(&s);
}

static int q_data(const scpi_req_t *req, scpi_out_t *out) {
    if (only_bus(req)) return only_bus(req);
    struct scope_serial s;
    scope_serial(&s);
    scpi_out_int(out, s.value);
    return SCPI_OK;
}

static int s_burst(const scpi_req_t *req) {
    static const char *const off[] = {"OFF", NULL};
    long n = 0;
    if (only_bus(req)) return only_bus(req);
    if (scpi_param_choice(req->params, off) != 0) {
        if (!scpi_param_long(req->params, &n)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
        if (n < 1 || n > (long)SCOPE_SER_BURST_MAX) return ERR_RANGE;
    }
    struct scope_serial s;
    scope_serial(&s);
    s.burst = (uint32_t)n;
    return store(&s);
}

static int q_burst(const scpi_req_t *req, scpi_out_t *out) {
    if (only_bus(req)) return only_bus(req);
    struct scope_serial s;
    scope_serial(&s);
    if (s.burst) scpi_out_int(out, (long)s.burst);
    else scpi_out_str(out, "OFF");
    return SCPI_OK;
}

static int s_idle(const scpi_req_t *req) {
    double v;
    if (only_bus(req)) return only_bus(req);
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!oscfmt_parse(req->params, "s", &v)) return SCPI_ERR_DATA_TYPE;
    v *= 1e6;
    if (!(v >= 0.5 && v < SCOPE_SER_IDLE_US_MAX + 0.5)) return ERR_RANGE;
    struct scope_serial s;
    scope_serial(&s);
    s.idle_us = (uint32_t)oscfmt_round(v);
    return store(&s);
}

static int q_idle(const scpi_req_t *req, scpi_out_t *out) {
    if (only_bus(req)) return only_bus(req);
    struct scope_serial s;
    scope_serial(&s);
    scpi_out_sci(out, (double)s.idle_us * 1e-6, 7);  // 8 digits: 1 us in 10 s
    return SCPI_OK;
}

// Ours: whether it can trigger, and the baud rate it uses (0: none known)
static int q_status(const scpi_req_t *req, scpi_out_t *out) {
    static const char *const words[] = {"OK,", "NOBAUD,", "TOOFAST,", "NOPARITY,"};
    _Static_assert(sizeof words / sizeof words[0] == SCOPE_SER_STATES, "a word per state");
    if (only_bus(req)) return only_bus(req);
    if (!scope_can_serial()) return ERR_HARDWARE;
    sertrig_poll();  // a DEC:UART command of this line counts
    uint32_t baud;
    scpi_out_str(out, words[scope_serial_state(&baud)]);
    scpi_out_int(out, (long)baud);
    return SCPI_OK;
}

static const scpi_cmd_t commands[] = {
    {":SBUS#:UART:TRIGger:TYPE", s_pick, q_pick, (void *)P_TYPE},
    {":SBUS#:UART:TRIGger:QUALifier", s_pick, q_pick, (void *)P_QUAL},
    {":SBUS#:UART:TRIGger:BASE", s_pick, q_pick, (void *)P_BASE},
    {":SBUS#:UART:TRIGger:DATA", s_data, q_data, NULL},
    {":SBUS#:UART:TRIGger:BURSt", s_burst, q_burst, NULL},
    {":SBUS#:UART:TRIGger:IDLE", s_idle, q_idle, NULL},
    {":SBUS#:UART:TRIGger:STATus", NULL, q_status, NULL},
};

void sertrig_scpi_register(void) { SCPI_REGISTER(commands); }
