#include "sertrig.h"

#include <string.h>

#include "decode_scpi.h"
#include "hot.h"
#include "oscfmt.h"
#include "scope.h"
#include "scpi.h"

#define ERR_RANGE -222     // a value outside its range
#define ERR_STATE -221     // not possible in the current state
#define ERR_HARDWARE -241  // the hardware has no such thing

FAST void sertrig_poll(void) {
    if (!scope_can_serial()) return;
    struct scope_trigger t;
    struct scope_serial_line l;
    scope_trigger(&t);
    decode_serial_line(&l, t.source);
    scope_set_serial_line(&l);  // nothing is written where it is the same
    scope_set_i2c_sda(decode_sda());
}

// ---- :TRIGger:UART:*, the last words Keysight's (4000X); OpenOSC has no UART trigger ----

enum { P_TYPE, P_QUAL, P_BASE };  // the settings that are a choice (ctx)

static const char *const types[] = {"RSTArt", "RSTOp", "RDATa", "PARityerror", "FRAMing", NULL};  // enum scope_serial_event
static const char *const type_replies[] = {"RSTA", "RSTO", "RDAT", "PAR", "FRAM"};
static const char *const quals[] = {"EQUal", "NOTequal", "GREaterthan", "LESSthan", NULL};        // enum scope_serial_qual
static const char *const qual_replies[] = {"EQU", "NOT", "GRE", "LESS"};
static const char *const bases[] = {"HEX", "ASCii", NULL};
static const char *const base_replies[] = {"HEX", "ASC"};
_Static_assert(sizeof type_replies / sizeof type_replies[0] == SCOPE_SE_COUNT, "a reply per event");
_Static_assert(sizeof qual_replies / sizeof qual_replies[0] == SCOPE_SQ_COUNT, "a reply per comparison");

static int store(const struct scope_serial *s) { return scope_set_serial(s) ? SCPI_OK : ERR_HARDWARE; }

static int s_pick(const scpi_req_t *req) {
    static const char *const *const words[] = {types, quals, bases};
    unsigned what = (unsigned)(uintptr_t)req->ctx;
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

// Hex (4 bits a digit) or binary (1); false: not one. More than 32 bits stay UINT32_MAX - 1, out of every range
static bool digits(const char *p, size_t n, unsigned bits, uint32_t *v) {
    uint32_t sum = 0;
    bool over = false;
    if (!n) return false;
    for (; n; n--, p++) {
        char c = *p >= 'a' ? (char)(*p - 32) : *p;
        unsigned d = c >= '0' && c <= '9' ? (unsigned)(c - '0') : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A') + 10U : 99U;
        if (d >> bits) return false;
        over = over || sum >> (32U - bits);
        sum = sum << bits | d;
    }
    *v = over ? UINT32_MAX - 1U : sum;
    return true;
}

// #Hnn or #Bnnnnnnnn
static bool based(const char *p, size_t n, uint32_t *v) {
    unsigned bits = n < 3 ? 0U : p[1] == 'H' || p[1] == 'h' ? 4U : p[1] == 'B' || p[1] == 'b' ? 1U : 0U;
    return bits && digits(p + 2, n - 2, bits, v);
}

// 0-255 in decimal, #Hnn or #Bnnnnnnnn, or a character in quotes, by its name where it has no sign ("CR")
static int s_data(const scpi_req_t *req) {
    const char *p = req->params;
    size_t n = strlen(p);
    long v = 0;
    if (!n) return SCPI_ERR_MISSING_PARAM;
    if (*p == '"' || *p == '\'') {
        if (n < 3 || p[n - 1] != *p) return SCPI_ERR_DATA_TYPE;
        v = n == 3 ? (uint8_t)p[1] : char_named(p + 1, n - 2);
        if (v < 0) return SCPI_ERR_ILLEGAL_VALUE;
    } else if (*p == '#') {
        uint32_t u;
        if (!based(p, n, &u)) return SCPI_ERR_DATA_TYPE;
        v = u > 255U ? 256 : (long)u;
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
    (void)req;
    struct scope_serial s;
    scope_serial(&s);
    scpi_out_int(out, s.value);
    return SCPI_OK;
}

static int s_burst(const scpi_req_t *req) {
    static const char *const off[] = {"OFF", NULL};
    long n = 0;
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
    (void)req;
    struct scope_serial s;
    scope_serial(&s);
    if (s.burst) scpi_out_int(out, (long)s.burst);
    else scpi_out_str(out, "OFF");
    return SCPI_OK;
}

static int s_idle(const scpi_req_t *req) {
    double v;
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
    (void)req;
    struct scope_serial s;
    scope_serial(&s);
    scpi_out_sci(out, (double)s.idle_us * 1e-6, 7);  // 8 digits: 1 us in 10 s
    return SCPI_OK;
}

// Ours: whether it can trigger, and the baud rate it uses (0: none known)
static int q_status(const scpi_req_t *req, scpi_out_t *out) {
    static const char *const words[] = {"OK,", "NOBAUD,", "TOOFAST,", "NOPARITY,"};
    _Static_assert(sizeof words / sizeof words[0] == SCOPE_SER_STATES, "a word per state");
    (void)req;
    if (!scope_can_serial()) return ERR_HARDWARE;
    sertrig_poll();  // a DEC:UART command of this line counts
    uint32_t baud;
    scpi_out_str(out, words[scope_serial_state(&baud)]);
    scpi_out_int(out, (long)baud);
    return SCPI_OK;
}

// ---- :TRIGger:I2C:*, as UART's ----

enum { I_TYPE, I_DIR, I_ACK, I_QUAL, I_ADDR, I_DATA, I_DATA2, I_MASK = 8 };  // I_MASK added to a value's: its mask

static const char *const i2c_types[] = {"STARt", "STOP", "RESTart", "ADDRess", "DATA", "NACKnowledge", NULL};
static const char *const i2c_type_replies[] = {"STAR", "STOP", "REST", "ADDR", "DATA", "NACK"};
static const char *const i2c_dirs[] = {"EITHer", "READ", "WRITe", NULL};
static const char *const i2c_dir_replies[] = {"EITH", "READ", "WRIT"};
static const char *const i2c_acks[] = {"ANY", "ACK", "NACK", NULL};
_Static_assert(sizeof i2c_type_replies / sizeof i2c_type_replies[0] == SCOPE_IE_COUNT, "a reply per event");
_Static_assert(sizeof i2c_dir_replies / sizeof i2c_dir_replies[0] == SCOPE_ID_COUNT, "a reply per direction");
_Static_assert(sizeof i2c_acks / sizeof i2c_acks[0] == SCOPE_IA_COUNT + 1, "a word per acknowledge");

static int store_i2c(const struct scope_i2c *s) { return scope_set_i2c(s) ? SCPI_OK : ERR_HARDWARE; }

static uint8_t *i2c_choice(struct scope_i2c *s, unsigned what) {
    return what == I_TYPE ? &s->event : what == I_DIR ? &s->dir : what == I_ACK ? &s->ack : &s->qual;
}

static int s_i2c_pick(const scpi_req_t *req) {
    static const char *const *const words[] = {i2c_types, i2c_dirs, i2c_acks, quals};
    unsigned what = (unsigned)(uintptr_t)req->ctx;
    int c = scpi_param_choice(req->params, words[what]);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    struct scope_i2c s;
    scope_i2c(&s);
    *i2c_choice(&s, what) = (uint8_t)c;
    return store_i2c(&s);
}

static int q_i2c_pick(const scpi_req_t *req, scpi_out_t *out) {
    static const char *const *const replies[] = {i2c_type_replies, i2c_dir_replies, i2c_acks, qual_replies};
    unsigned what = (unsigned)(uintptr_t)req->ctx;
    struct scope_i2c s;
    scope_i2c(&s);
    scpi_out_str(out, replies[what][*i2c_choice(&s, what)]);
    return SCPI_OK;
}

static uint8_t *i2c_value(struct scope_i2c *s, unsigned what, uint8_t **mask) {
    *mask = what == I_ADDR ? &s->addr_mask : what == I_DATA ? &s->mask : &s->mask2;
    return what == I_ADDR ? &s->addr : what == I_DATA ? &s->value : &s->value2;
}

// Decimal, #H, #B, 0xnn or Keysight's "0xnn"; -1 or 0xFFFFFFFF, any
static int i2c_number(const char *p, long *v) {
    size_t n = strlen(p);
    if (!n) return SCPI_ERR_MISSING_PARAM;
    if ((*p == '"' || *p == '\'') && n > 2 && p[n - 1] == *p) p++, n -= 2;
    uint32_t u;
    bool hex = n > 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X');
    if (!hex && *p != '#') return scpi_param_long(p, v) ? SCPI_OK : SCPI_ERR_DATA_TYPE;
    if (!(hex ? digits(p + 2, n - 2, 4, &u) : based(p, n, &u))) return SCPI_ERR_DATA_TYPE;
    *v = u == UINT32_MAX ? -1 : u > 255U ? 256 : (long)u;
    return SCPI_OK;
}

static int s_i2c_value(const scpi_req_t *req) {
    unsigned what = (unsigned)(uintptr_t)req->ctx;
    bool to_mask = what >= I_MASK;
    long v, top = what % I_MASK == I_ADDR ? 127 : 255;
    int e = i2c_number(req->params, &v);
    if (e) return e;
    if (v < (to_mask ? 0 : -1) || v > top) return ERR_RANGE;
    struct scope_i2c s;
    scope_i2c(&s);
    uint8_t *mask, *value = i2c_value(&s, what % I_MASK, &mask);
    *mask = (uint8_t)(to_mask ? v : v < 0 ? 0 : top);
    if (!to_mask) *value = (uint8_t)(v < 0 ? 0 : v);
    return store_i2c(&s);
}

static int q_i2c_value(const scpi_req_t *req, scpi_out_t *out) {
    unsigned what = (unsigned)(uintptr_t)req->ctx;
    struct scope_i2c s;
    scope_i2c(&s);
    uint8_t *mask, *value = i2c_value(&s, what % I_MASK, &mask);
    scpi_out_int(out, what >= I_MASK ? *mask : *mask ? *value : -1);
    return SCPI_OK;
}

static int s_i2c_byte(const scpi_req_t *req) {
    static const char *const any[] = {"ANY", NULL};
    long n = 0;
    if (scpi_param_choice(req->params, any) != 0) {
        if (!scpi_param_long(req->params, &n)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
        if (n < 1 || n > (long)SCOPE_I2C_BYTE_MAX) return ERR_RANGE;
    }
    struct scope_i2c s;
    scope_i2c(&s);
    s.nth = (uint16_t)n;
    return store_i2c(&s);
}

static int q_i2c_byte(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_i2c s;
    scope_i2c(&s);
    if (s.nth) scpi_out_int(out, s.nth);
    else scpi_out_str(out, "ANY");
    return SCPI_OK;
}

// Ours: whether it can trigger, and SDA's channel
static int q_i2c_status(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (!scope_can_i2c()) return ERR_HARDWARE;
    sertrig_poll();
    scpi_out_str(out, scope_i2c_both() ? "OK,CHAN" : "ONECHAN,CHAN");
    scpi_out_int(out, scope_i2c_sda());
    return SCPI_OK;
}

static const scpi_cmd_t commands[] = {
    {":TRIGger:I2C:TYPE", s_i2c_pick, q_i2c_pick, (void *)I_TYPE},
    {":TRIGger:I2C:DIRection", s_i2c_pick, q_i2c_pick, (void *)I_DIR},
    {":TRIGger:I2C:ACKNowledge", s_i2c_pick, q_i2c_pick, (void *)I_ACK},
    {":TRIGger:I2C:QUALifier", s_i2c_pick, q_i2c_pick, (void *)I_QUAL},
    {":TRIGger:I2C:PATTern:ADDRess", s_i2c_value, q_i2c_value, (void *)I_ADDR},
    {":TRIGger:I2C:PATTern:DATA", s_i2c_value, q_i2c_value, (void *)I_DATA},
    {":TRIGger:I2C:PATTern:DATa2", s_i2c_value, q_i2c_value, (void *)I_DATA2},
    {":TRIGger:I2C:PATTern:ADDRess:MASK", s_i2c_value, q_i2c_value, (void *)(I_ADDR + I_MASK)},
    {":TRIGger:I2C:PATTern:DATA:MASK", s_i2c_value, q_i2c_value, (void *)(I_DATA + I_MASK)},
    {":TRIGger:I2C:PATTern:DATa2:MASK", s_i2c_value, q_i2c_value, (void *)(I_DATA2 + I_MASK)},
    {":TRIGger:I2C:BYTE", s_i2c_byte, q_i2c_byte, NULL},
    {":TRIGger:I2C:STATus", NULL, q_i2c_status, NULL},
    {":TRIGger:UART:TYPE", s_pick, q_pick, (void *)P_TYPE},
    {":TRIGger:UART:QUALifier", s_pick, q_pick, (void *)P_QUAL},
    {":TRIGger:UART:BASE", s_pick, q_pick, (void *)P_BASE},
    {":TRIGger:UART:DATA", s_data, q_data, NULL},
    {":TRIGger:UART:BURSt", s_burst, q_burst, NULL},
    {":TRIGger:UART:IDLE", s_idle, q_idle, NULL},
    {":TRIGger:UART:STATus", NULL, q_status, NULL},
};

void sertrig_scpi_register(void) { SCPI_REGISTER(commands); }
