#include "scpi.h"

#include <limits.h>
#include <string.h>

static struct {
    const scpi_cmd_t *cmd;
    size_t n;
#ifdef FLASH_FOR_APP
    const char *prefix;  // scpi_register_prefixed; NULL: the commands as they are
#endif
} tables[SCPI_MAX_TABLES];
static size_t ntables;
static const char *idn_serial = "0", *idn_version = "0";
static int errq[SCPI_ERR_QUEUE];
static size_t err_head, err_count;
static uint8_t esr;  // the standard event status register (IEEE 488.2 11.5.1): set by errors and *OPC, cleared by *ESR?
#ifdef FLASH_FOR_APP
static void (*before_set)(const char *pattern);
void scpi_before_set(void (*fn)(const char *pattern)) { before_set = fn; }
static const char *idn_model = "HDS25S";
void scpi_set_model(const char *name) { idn_model = name; }
#define IDN_HEAD "FreeHDS,", idn_model, ","
#else
#define IDN_HEAD "FreeHDS,HDS25S,"
#endif

static char upper(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c; }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
static bool is_short(char c) { return (c >= 'A' && c <= 'Z') || is_digit(c); }

static bool caseeq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (upper(a[i]) != upper(b[i])) return false;
    }
    return true;
}

// --- errors ----------------------------------------------------------------------------------------------

void scpi_error_push(int code) {
    if (code == 0) return;
    // the event bit of the error's class: command -1xx, execution -2xx, device -3xx (and our own), query -4xx
    esr |= code <= -100 && code > -200 ? SCPI_ESR_CME : code <= -200 && code > -300 ? SCPI_ESR_EXE
         : code <= -400 && code > -500 ? SCPI_ESR_QYE : SCPI_ESR_DDE;
    if (err_count == SCPI_ERR_QUEUE) {  // full: the newest slot reports the overflow (SCPI-99 21.8)
        errq[(err_head + SCPI_ERR_QUEUE - 1) % SCPI_ERR_QUEUE] = SCPI_ERR_QUEUE_OVERFLOW;
        return;
    }
    errq[(err_head + err_count) % SCPI_ERR_QUEUE] = code;
    err_count++;
}

uint8_t scpi_esr_take(void) {
    uint8_t v = esr;
    esr = 0;
    return v;
}

uint8_t scpi_stb(uint8_t ese) {
    return (uint8_t)((err_count ? SCPI_STB_EAV : 0) | ((esr & ese) ? SCPI_STB_ESB : 0));
}

int scpi_error_pop(void) {
    if (err_count == 0) return 0;
    int code = errq[err_head];
    err_head = (err_head + 1) % SCPI_ERR_QUEUE;
    err_count--;
    return code;
}

static const char *error_text(int code) {
    switch (code) {
    case 0: return "No error";
    case SCPI_ERR_DATA_TYPE: return "Data type error";
    case SCPI_ERR_PARAM_NOT_ALLOWED: return "Parameter not allowed";
    case SCPI_ERR_MISSING_PARAM: return "Missing parameter";
    case SCPI_ERR_UNDEFINED_HEADER: return "Undefined header";
    case SCPI_ERR_TOO_MUCH_DATA: return "Too much data";
    case SCPI_ERR_ILLEGAL_VALUE: return "Illegal parameter value";
    case -221: return "Settings conflict";  // the codes OpenOSC's commands use (SCPI-99 21.8.9)
    case -222: return "Data out of range";
    case -230: return "Data corrupt or stale";
    case -241: return "Hardware missing";
#ifdef FLASH_FOR_APP
    case -161: return "Invalid block data";  // SOUR:ARB:DATA's block (scpi_chan.c)
    case -168: return "Block data not allowed";
    case -256: return "File name not found";  // MMEM (shots_scpi.c); the loaders keep their bytes
    case -257: return "File name error";
#endif
    case SCPI_ERR_QUEUE_OVERFLOW: return "Queue overflow";
    case SCPI_ERR_INPUT_OVERRUN: return "Input buffer overrun";
    default: return "Execution error";
    }
}

// --- output ----------------------------------------------------------------------------------------------

void scpi_out_bytes(scpi_out_t *out, const void *data, size_t n) {
    if (out->overflow || n > out->cap - out->len) {
        out->overflow = true;
        return;
    }
    memcpy(out->buf + out->len, data, n);
    out->len += n;
}

void scpi_out_str(scpi_out_t *out, const char *s) { scpi_out_bytes(out, s, strlen(s)); }

static size_t utoa_rev(unsigned long long v, char *b) {  // digits in reverse order
    size_t n = 0;
    do {
        b[n++] = (char)('0' + v % 10U);
        v /= 10U;
    } while (v);
    return n;
}

static void out_udec(scpi_out_t *out, unsigned long long v, size_t min_digits) {
    char r[24], b[24];
    size_t n = utoa_rev(v, r);
    while (n < min_digits) r[n++] = '0';
    for (size_t i = 0; i < n; i++) b[i] = r[n - 1 - i];
    scpi_out_bytes(out, b, n);
}

void scpi_out_int(scpi_out_t *out, long v) {
    unsigned long long u = (unsigned long long)v;
    if (v < 0) {
        scpi_out_bytes(out, "-", 1);
        u = 0ULL - u;
    }
    out_udec(out, u, 1);
}

void scpi_out_sci(scpi_out_t *out, double v, int digits) {
    if (digits < 0) digits = 0;
    if (digits > 15) digits = 15;
    if (v != v) {
        scpi_out_str(out, "9.91e+37");  // SCPI's NaN
        return;
    }
    if (v < 0) {
        scpi_out_bytes(out, "-", 1);
        v = -v;
    }
    if (v > 1.7976931348623157e308) {
        scpi_out_str(out, "9.9e+37");  // SCPI's infinity
        return;
    }
    int e = 0;
    double scaled = 0;
    if (v >= 1e-300) {  // smaller (and zero) prints as zero
        double p = 1.0;  // exact powers of ten up to 1e22 keep the scaling to one rounding
        if (v >= 1.0) {
            while (v >= p * 10.0) {
                p *= 10.0;
                e++;
            }
            scaled = v / p;
        } else {
            while (v * p < 1.0) {
                p *= 10.0;
                e--;
            }
            scaled = v * p;
        }
    }
    unsigned long long lim = 1, m;
    for (int i = 0; i < digits; i++) lim *= 10U;
    double t = scaled * (double)lim;
    m = (unsigned long long)t;
    double frac = t - (double)m;
    if (frac > 0.5 || (frac == 0.5 && (m & 1U))) m++;  // ties to even, as printf
    if (m >= lim * 10U) {  // rounded up to 10.0...
        m /= 10U;
        e++;
    }
    char r[24];
    size_t n = utoa_rev(m, r);
    while (n < (size_t)digits + 1) r[n++] = '0';
    scpi_out_bytes(out, &r[n - 1], 1);
    if (digits > 0) {
        scpi_out_bytes(out, ".", 1);
        for (size_t i = n - 1; i-- > 0;) scpi_out_bytes(out, &r[i], 1);
    }
    scpi_out_bytes(out, e < 0 ? "e-" : "e+", 2);
    out_udec(out, (unsigned long long)(e < 0 ? -e : e), 2);
}

// Small data is copied into buf; larger data is sent from where it is, so it must outlive the transfer.
static void out_data(scpi_out_t *out, const void *data, size_t n) {
    if (n <= out->cap - out->len && !out->overflow) {
        scpi_out_bytes(out, data, n);
    } else {
        out->ext = data;
        out->ext_len = n;
    }
}

void scpi_out_block(scpi_out_t *out, const void *data, size_t n) {
    char r[24];
    size_t d = utoa_rev(n, r);
    scpi_out_bytes(out, "#", 1);
    char c = (char)('0' + d);  // d <= 9 for any size_t below 1e9
    scpi_out_bytes(out, &c, 1);
    out_udec(out, n, 1);
    out_data(out, data, n);
}

// --- parameters ------------------------------------------------------------------------------------------

bool scpi_param_next(const char **p, char *tok, size_t cap) {
    const char *s = *p;
    while (is_blank(*s)) s++;
    if (*s == '\0' || cap == 0) return false;
    size_t n = 0;
    if (*s == '"' || *s == '\'') {
        char q = *s++;
        while (*s && *s != q) {
            if (n + 1 >= cap) return false;
            tok[n++] = *s++;
        }
        if (*s == q) s++;
        while (*s && *s != ',') s++;
    } else {
        while (*s && *s != ',') {
            if (n + 1 >= cap) return false;
            tok[n++] = *s++;
        }
        while (n > 0 && is_blank(tok[n - 1])) n--;
    }
    tok[n] = '\0';
    if (*s == ',') s++;
    *p = s;
    return true;
}

static bool only_blanks(const char *s) {
    while (is_blank(*s)) s++;
    return *s == '\0';
}

static double pow10_exact(int n) {  // exact up to 1e22
    double p = 1.0;
    while (n-- > 0) p *= 10.0;
    return p;
}

// Decimal number with optional sign, fraction and exponent (newlib's strtod pulls in its stdio stubs).
static const char *parse_number(const char *s, double *v) {
    const char *p = s;
    bool neg = *p == '-';
    if (*p == '+' || *p == '-') p++;
    unsigned long long m = 0;
    int scale = 0, digits = 0;
    for (; is_digit(*p); p++, digits++) {
        if (m < 100000000000000000ULL) m = m * 10U + (unsigned)(*p - '0');
        else scale++;
    }
    if (*p == '.') {
        for (p++; is_digit(*p); p++, digits++) {
            if (m < 100000000000000000ULL) {
                m = m * 10U + (unsigned)(*p - '0');
                scale--;
            }
        }
    }
    if (digits == 0) return s;
    if (*p == 'e' || *p == 'E') {
        const char *q = p + 1;
        bool eneg = *q == '-';
        if (*q == '+' || *q == '-') q++;
        if (is_digit(*q)) {
            int e = 0;
            for (; is_digit(*q); q++) {
                if (e < 1000) e = e * 10 + (*q - '0');
            }
            scale += eneg ? -e : e;
            p = q;
        }
    }
    double x = (double)m;
    while (scale > 22) {
        x *= 1e22;
        scale -= 22;
    }
    while (scale < -22) {
        x /= 1e22;
        scale += 22;
    }
    x = scale >= 0 ? x * pow10_exact(scale) : x / pow10_exact(-scale);
    *v = neg ? -x : x;
    return p;
}

bool scpi_param_long(const char *tok, long *v) {
    const char *p = tok;
    bool neg = *p == '-';
    if (*p == '+' || *p == '-') p++;
    if (!is_digit(*p)) return false;
    unsigned long x = 0;
    for (; is_digit(*p); p++) {
        unsigned long d = (unsigned long)(*p - '0');
        if (x > ((unsigned long)LONG_MAX - d) / 10U) return false;
        x = x * 10U + d;
    }
    if (!only_blanks(p)) return false;
    *v = neg ? -(long)x : (long)x;
    return true;
}

bool scpi_param_number(const char *tok, double *v, const char **unit) {
    double x;
    const char *end = parse_number(tok, &x);
    if (end == tok) return false;
    while (is_blank(*end)) end++;
    if (unit) {
        *unit = end;
    } else if (*end) {
        return false;
    }
    *v = x;
    return true;
}

bool scpi_mnemonic_match(const char *node, size_t node_len, const char *tok, size_t tok_len) {
    size_t nd = node_len, td = tok_len;  // a numeric suffix (CHANnel1) must match whole: CHAN1, CHANNEL1
    while (nd > 0 && is_digit(node[nd - 1])) nd--;
    while (td > 0 && is_digit(tok[td - 1])) td--;
    if (nd > 0 && nd < node_len) {
        if (node_len - nd != tok_len - td || !caseeq(node + nd, tok + td, node_len - nd)) return false;
        node_len = nd;
        tok_len = td;
    }
    size_t short_len = 0;
    while (short_len < node_len && is_short(node[short_len])) short_len++;
    if (short_len == 0) short_len = node_len;
    return tok_len >= short_len && tok_len <= node_len && caseeq(node, tok, tok_len);
}

int scpi_param_choice(const char *tok, const char *const *choices) {
    size_t n = strlen(tok);
    for (int i = 0; choices[i]; i++) {
        if (scpi_mnemonic_match(choices[i], strlen(choices[i]), tok, n)) return i;
    }
    return -1;
}

bool scpi_param_bool(const char *tok, bool *v) {
    static const char *const words[] = {"OFF", "ON", "0", "1", NULL};
    int i = scpi_param_choice(tok, words);
    if (i < 0) return false;
    *v = (i & 1) != 0;
    return true;
}

// --- matching and execution ------------------------------------------------------------------------------

static bool match(const char *pat, const char *h, size_t hlen, scpi_req_t *req) {
    if (pat[0] == '*' || h[0] == '*') return hlen == strlen(pat) && caseeq(pat, h, hlen);
    const char *hend = h + hlen;
    if (*pat == ':') pat++;
    if (h < hend && *h == ':') h++;
    req->nsuffix = 0;
    for (;;) {
        const char *pe = pat, *he = h;
        while (*pe && *pe != ':') pe++;
        while (he < hend && *he != ':') he++;
        size_t pl = (size_t)(pe - pat), tl = (size_t)(he - h);
        if (pl > 0 && pat[pl - 1] == '#') {
            pl--;
            size_t d = tl;
            while (d > 0 && is_digit(h[d - 1])) d--;
            int val = 1;
            if (d < tl) {
                if (tl - d > 4) return false;
                val = 0;
                for (size_t i = d; i < tl; i++) val = val * 10 + (h[i] - '0');
            }
            if (req->nsuffix < SCPI_MAX_SUFFIX) req->suffix[req->nsuffix++] = val;
            tl = d;
        }
        if (!scpi_mnemonic_match(pat, pl, h, tl)) return false;
        bool pmore = *pe == ':', hmore = he < hend;
        if (pmore != hmore) return false;
        if (!pmore) return true;
        pat = pe + 1;
        h = he + 1;
    }
}

#ifdef FLASH_FOR_APP
// The header after PREFIX (a ':' before it is fine), *n its new length; NULL without it or with nothing behind it
static const char *after_prefix(const char *prefix, const char *h, size_t *n) {
    size_t skip = strlen(prefix);
    if (*h == ':') h++, --*n;
    if (*n <= skip || !caseeq(h, prefix, skip) || h[skip] == ':') return NULL;
    *n -= skip;
    return h + skip;
}
#endif

static void reply_error(scpi_out_t *out, size_t mark) {
    out->len = mark;
    out->overflow = false;
    out->ext = NULL;
    out->ext_len = 0;
    out->more = NULL;
    out->raw = false;
    scpi_out_str(out, "error");
}

static void run(char *cmd, scpi_out_t *out, bool *replied) {
    while (is_blank(*cmd)) cmd++;
    size_t n = strlen(cmd);
    while (n > 0 && is_blank(cmd[n - 1])) cmd[--n] = '\0';
    if (n == 0) return;
    char *e = cmd;
    while (*e && !is_blank(*e)) e++;
    size_t hlen = (size_t)(e - cmd);
    char *params = e;
    while (is_blank(*params)) params++;
    bool query = cmd[hlen - 1] == '?';
    if (query) hlen--;

    scpi_req_t req = {.suffix = {1, 1, 1, 1}, .params = params};
    const scpi_cmd_t *hit = NULL;
    for (size_t t = 0; t < ntables && hlen > 0 && !hit; t++) {
        const char *h = cmd;
        size_t hn = hlen;
#ifdef FLASH_FOR_APP
        if (tables[t].prefix && !(h = after_prefix(tables[t].prefix, cmd, &hn))) continue;
#endif
        for (size_t i = 0; i < tables[t].n && !hit; i++) {
            if (match(tables[t].cmd[i].pattern, h, hn, &req)) hit = &tables[t].cmd[i];
        }
    }
    if (!query) {
        if (!hit || !hit->set) {
            scpi_error_push(SCPI_ERR_UNDEFINED_HEADER);
            return;
        }
        req.ctx = hit->ctx;
#ifdef FLASH_FOR_APP
        if (before_set) before_set(hit->pattern);
#endif
        scpi_error_push(hit->set(&req));
        return;
    }
    if (out->ext || out->raw) {  // a binary reply must be the last one on its line
        scpi_error_push(SCPI_ERR_TOO_MUCH_DATA);
        return;
    }
    if (*replied) scpi_out_bytes(out, ";", 1);
    *replied = true;
    size_t mark = out->len;
    if (!hit || !hit->query) {
        scpi_error_push(SCPI_ERR_UNDEFINED_HEADER);
        reply_error(out, mark);
        return;
    }
    req.ctx = hit->ctx;
    int r = hit->query(&req, out);
    if (r == 0 && out->overflow) r = SCPI_ERR_TOO_MUCH_DATA;
    if (r != 0) {
        scpi_error_push(r);
        reply_error(out, mark);
    }
}

static uint32_t lines;

uint32_t scpi_lines(void) { return lines; }

bool scpi_execute(char *line, size_t len, scpi_out_t *out) {
    lines++;
    out->len = 0;
    out->ext = NULL;
    out->ext_len = 0;
    out->more = NULL;
    out->raw = out->tail_nl = out->overflow = false;
    while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n')) len--;
    if (out->cap < 8) return false;
    if (len > SCPI_LINE_MAX) {
        scpi_error_push(SCPI_ERR_INPUT_OVERRUN);
        if (!memchr(line, '?', len)) return false;
        scpi_out_str(out, "error\n");
        return true;
    }
    line[len] = '\0';  // parsed in place

    out->cap--;  // room for the final '\n'
    bool replied = false;
    char quote = 0, *seg = line;
    for (char *c = line;; c++) {
        char ch = *c;
        if (quote) {
            if (ch == quote) {
                quote = 0;
            } else if (ch) {
                continue;
            }
        } else if (ch == '"' || ch == '\'') {
            quote = ch;
            continue;
        }
        if (ch == ';' || ch == '\0') {
            *c = '\0';
            run(seg, out, &replied);
            if (ch == '\0') break;
            seg = c + 1;
        }
    }
    out->cap++;
    if (!replied) return false;
    if (out->ext) {
        out->tail_nl = !out->raw;
    } else if (!out->raw) {
        out->buf[out->len++] = '\n';
    }
    return true;
}

// --- registry and built-ins ------------------------------------------------------------------------------

bool scpi_register_table(const scpi_cmd_t *table, size_t n) {
    if (ntables == SCPI_MAX_TABLES || !table) return false;
    for (size_t i = 0; i < n; i++) {
        if (!table[i].pattern || !table[i].pattern[0]) return false;
    }
#ifdef FLASH_FOR_APP
    tables[ntables].prefix = NULL;
#endif
    tables[ntables].cmd = table;
    tables[ntables++].n = n;
    return true;
}

#ifdef FLASH_FOR_APP
bool scpi_register_prefixed(const char *prefix, const scpi_cmd_t *table, size_t n) {
    if (!scpi_register_table(table, n)) return false;
    tables[ntables - 1].prefix = prefix;
    return true;
}
#endif

// "FreeHDS,<model>,<serial>,<version>", cut to fit CAP (NUL included); the length without the NUL. Our own identity,
// never OpenOSC's (owner, 2026-12-11): SYST:CAP? OPENOSC= tells a panel the command level.
size_t scpi_idn(char *buf, size_t cap) {
    const char *parts[] = {IDN_HEAD, idn_serial, ",", idn_version};
    size_t n = 0;
    for (unsigned i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        for (const char *p = parts[i]; *p && n + 1 < cap; p++) buf[n++] = *p;
    }
    if (cap) buf[n] = '\0';
    return n;
}

static int q_idn(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    char idn[96];
    scpi_idn(idn, sizeof idn);
    scpi_out_str(out, idn);
    return SCPI_OK;
}

static int s_cls(const scpi_req_t *req) {
    (void)req;
    err_head = err_count = 0;
    esr = 0;
    return SCPI_OK;
}

// Every command has finished when the next one runs, so *OPC sets its event bit at once and *OPC? answers 1
static int s_opc(const scpi_req_t *req) {
    (void)req;
    esr |= SCPI_ESR_OPC;
    return SCPI_OK;
}

static int q_opc(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, "1");
    return SCPI_OK;
}

static int q_err(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    int code = scpi_error_pop();
    scpi_out_int(out, code);
    scpi_out_str(out, ",\"");
    scpi_out_str(out, error_text(code));
    scpi_out_str(out, "\"");
    return SCPI_OK;
}

static const scpi_cmd_t builtins[] = {
    {"*IDN", NULL, q_idn, NULL},
    {"*CLS", s_cls, NULL, NULL},
    {"*OPC", s_opc, q_opc, NULL},
    {":SYSTem:ERRor", NULL, q_err, NULL},
    {":SYSTem:ERRor:NEXT", NULL, q_err, NULL},
};

void scpi_init(const char *serial, const char *version) {
    ntables = 0;
    err_head = err_count = 0;
    esr = 0;
    idn_serial = serial ? serial : "0";
    idn_version = version ? version : "0";
    SCPI_REGISTER(builtins);
}
