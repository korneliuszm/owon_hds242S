// Host test of src/scpi.c and src/oscfmt.c: cmake -S tests -B build-host && cmake --build build-host && ctest --test-dir build-host
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "oscfmt.h"
#include "scpi.h"
#include "stock_fmt.h"

static int failures, checks;

#define CHECK(cond)                                                     \
    do {                                                                \
        checks++;                                                       \
        if (!(cond)) {                                                  \
            failures++;                                                 \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                               \
    } while (0)

static char buf[512];
static scpi_out_t out = {.buf = buf, .cap = sizeof buf};
static char reply[1024];
static size_t reply_len;

// Runs a line; returns the reply as the transport would send it ("" when none).
static const char *run(const char *line) {
    static char lb[2048];  // scpi_execute parses in place
    size_t n = strlen(line);
    CHECK(n < sizeof lb);
    memcpy(lb, line, n + 1);
    reply_len = 0;
    if (scpi_execute(lb, n, &out)) {
        memcpy(reply, out.buf, out.len);
        reply_len = out.len;
        if (out.ext) {
            memcpy(reply + reply_len, out.ext, out.ext_len);
            reply_len += out.ext_len;
        }
        if (out.tail_nl) reply[reply_len++] = '\n';
    }
    reply[reply_len] = '\0';
    return reply;
}

#define EXPECT(line, want)                                                         \
    do {                                                                           \
        const char *got_ = run(line);                                              \
        checks++;                                                                  \
        if (strcmp(got_, want) != 0) {                                             \
            failures++;                                                            \
            printf("%s:%d: %s -> \"%s\", want \"%s\"\n", __FILE__, __LINE__, line, got_, want); \
        }                                                                          \
    } while (0)

static double hscale = 1e-3;
static int last_suffix[SCPI_MAX_SUFFIX], last_nsuffix;
static char last_param[64];
static const char *mode = "OSC";

static int set_hscale(const scpi_req_t *req) {
    double v;
    const char *unit;
    if (!scpi_param_number(req->params, &v, &unit)) return SCPI_ERR_DATA_TYPE;
    if (strcmp(unit, "us") == 0) v *= 1e-6;
    hscale = v;
    return SCPI_OK;
}

static int q_hscale(const scpi_req_t *req, scpi_out_t *o) {
    (void)req;
    scpi_out_sci(o, hscale, 0);
    return SCPI_OK;
}

static int set_ch(const scpi_req_t *req) {
    memcpy(last_suffix, req->suffix, sizeof last_suffix);
    last_nsuffix = req->nsuffix;
    snprintf(last_param, sizeof last_param, "%s", req->params);
    return SCPI_OK;
}

static int q_ch(const scpi_req_t *req, scpi_out_t *o) {
    scpi_out_str(o, "CH");
    scpi_out_int(o, req->suffix[0]);
    scpi_out_str(o, req->nsuffix == 2 ? ":" : "");
    if (req->nsuffix == 2) scpi_out_int(o, req->suffix[1]);
    return SCPI_OK;
}

static int q_chan(const scpi_req_t *req, scpi_out_t *o) {
    (void)req;
    scpi_out_str(o, "ON");
    return SCPI_OK;
}

// A choice command registered by a test table, as any module would
static int set_mode(const scpi_req_t *req) {
    static const char *const modes[] = {"OSC", "DMM", "AG", NULL};
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    int i = scpi_param_choice(req->params, modes);
    if (i < 0) return SCPI_ERR_ILLEGAL_VALUE;
    mode = modes[i];
    return SCPI_OK;
}
static int q_mode(const scpi_req_t *req, scpi_out_t *o) {
    (void)req;
    scpi_out_str(o, mode);
    return SCPI_OK;
}
static const scpi_cmd_t mode_cmds[] = {{":MODe", set_mode, q_mode, NULL}};

static uint8_t big[600];
// A raw reply, as the screenshot pieces: 4-byte length, the data, no '\n'.
static void out_raw_block(scpi_out_t *o, const void *data, size_t n) {
    uint8_t h[4] = {(uint8_t)n, (uint8_t)(n >> 8), (uint8_t)(n >> 16), (uint8_t)(n >> 24)};
    scpi_out_bytes(o, h, 4);
    if (n <= o->cap - o->len) {
        scpi_out_bytes(o, data, n);
    } else {
        o->ext = data;
        o->ext_len = n;
    }
    o->raw = true;
}
static int q_wave(const scpi_req_t *req, scpi_out_t *o) {
    (void)req;
    out_raw_block(o, big, sizeof big);
    return SCPI_OK;
}
static int q_small_le(const scpi_req_t *req, scpi_out_t *o) {
    (void)req;
    out_raw_block(o, "ab", 2);
    return SCPI_OK;
}
static int q_ieee(const scpi_req_t *req, scpi_out_t *o) {
    (void)req;
    scpi_out_block(o, "hello", 5);
    return SCPI_OK;
}
static int q_ieee_big(const scpi_req_t *req, scpi_out_t *o) {
    (void)req;
    scpi_out_block(o, big, sizeof big);
    return SCPI_OK;
}
static int q_flood(const scpi_req_t *req, scpi_out_t *o) {
    (void)req;
    for (int i = 0; i < 100; i++) scpi_out_str(o, "0123456789");
    return SCPI_OK;
}
static int q_fail(const scpi_req_t *req, scpi_out_t *o) {
    (void)req;
    scpi_out_str(o, "partial");
    return SCPI_ERR_EXEC;
}

static const scpi_cmd_t cmds[] = {
    {":HORizontal:SCALe", set_hscale, q_hscale, NULL},
    {":CH#:SCALe", set_ch, q_ch, NULL},
    {":MEASurement:CH#:ITEM#", NULL, q_ch, NULL},
    {":CHANnel", NULL, q_chan, NULL},
    {":DATA:WAVE:SCREEN:CH#", NULL, q_wave, NULL},
    {":TEST:SMALl", NULL, q_small_le, NULL},
    {":TEST:IEEE", NULL, q_ieee, NULL},
};
static const scpi_cmd_t more_cmds[] = {  // a second table, matched after the first
    {":TEST:BIG", NULL, q_ieee_big, NULL},
    {":TEST:FLOOD", NULL, q_flood, NULL},
    {":TEST:FAIL", NULL, q_fail, NULL},
};
static const scpi_cmd_t empty_pattern[] = {{"", NULL, q_fail, NULL}};

static void setup(void) {
    scpi_init("SER123", "0.15.0");  // X.Y.Z since 0.15.0; units before it report X.Y
    CHECK(SCPI_REGISTER(cmds));
    CHECK(!SCPI_REGISTER(empty_pattern));
    CHECK(SCPI_REGISTER(more_cmds));
}

static void test_basics(void) {
    setup();
    EXPECT("*IDN?", "FreeHDS,HDS25S,SER123,0.15.0\n");
    char idn[64];  // the text USART0 answers too (log.c): the same on both links
    CHECK(scpi_idn(idn, sizeof idn) == 28 && strcmp(idn, "FreeHDS,HDS25S,SER123,0.15.0") == 0);
    CHECK(scpi_idn(idn, 13) == 12 && strcmp(idn, "FreeHDS,HDS2") == 0);  // cut to the buffer
    CHECK(scpi_idn(idn, 0) == 0);
    EXPECT("*idn?\r", "FreeHDS,HDS25S,SER123,0.15.0\n");
    EXPECT("  *IDN?  ", "FreeHDS,HDS25S,SER123,0.15.0\n");
    EXPECT("*IDN", "");                       // no set form: error queued, no reply
    EXPECT(":SYST:ERR?", "-113,\"Undefined header\"\n");
    EXPECT(":SYSTem:ERRor:NEXT?", "0,\"No error\"\n");
    EXPECT("*OPC?", "1\n");
    EXPECT("", "");
    EXPECT(";;", "");
}

static void test_mnemonics(void) {
    setup();
    EXPECT(":HORizontal:SCALe?", "1e-03\n");
    EXPECT(":hor:scal 2e-5", "");
    EXPECT(":HOR:SCAL?", "2e-05\n");
    EXPECT(":HORIzontal:SCALe 20us", "");     // the form hds25s.py sends
    EXPECT("HORIZONTAL:SCALE?", "2e-05\n");
    EXPECT(":Hori:Sca?", "error\n");          // SCA is shorter than SCAL
    EXPECT(":HO:SCAL?", "error\n");
    EXPECT(":HORIZONTALS:SCAL?", "error\n");
    EXPECT(":HOR?", "error\n");
    EXPECT(":HOR:SCAL:X?", "error\n");
    EXPECT(":SYST:ERR?", "-113,\"Undefined header\"\n");
    CHECK(scpi_mnemonic_match("SCREEN", 6, "screen", 6));
    CHECK(!scpi_mnemonic_match("SCREEN", 6, "SCR", 3));
    static const char *const chans[] = {"CHANnel1", "CHANnel2", NULL};  // a numeric suffix matches whole
    CHECK(scpi_param_choice("CHAN2", chans) == 1 && scpi_param_choice("channel1", chans) == 0);
    CHECK(scpi_param_choice("CHAN", chans) < 0 && scpi_param_choice("CHAN12", chans) < 0 && scpi_param_choice("CHA1", chans) < 0);
    static const char *const bools[] = {"OFF", "ON", "0", "1", NULL};
    CHECK(scpi_param_choice("1", bools) == 3 && scpi_param_choice("10", bools) < 0);
}

static void test_suffix(void) {
    setup();
    EXPECT(":CH2:SCAL?", "CH2\n");
    EXPECT(":CH:SCAL?", "CH1\n");
    EXPECT(":ch1:scale?", "CH1\n");
    EXPECT(":CH2:SCALe 0.5", "");
    CHECK(last_suffix[0] == 2 && last_nsuffix == 1 && strcmp(last_param, "0.5") == 0);
    EXPECT(":MEAS:CH2:ITEM3?", "CH2:3\n");
    EXPECT(":MEASurement:CH1:ITEM12?", "CH1:12\n");
    EXPECT(":CHAN?", "ON\n");                 // not CH# with nothing after it
    EXPECT(":CHANnel?", "ON\n");
    EXPECT(":CH12345:SCAL?", "error\n");      // more than four suffix digits
}

static void test_mode(void) {
    setup();
    mode = "OSC";
    SCPI_REGISTER(mode_cmds);
    EXPECT(":MODe?", "OSC\n");
    EXPECT(":MOD DMM", "");
    EXPECT(":mode?", "DMM\n");
    EXPECT(":MODe nonsense", "");
    EXPECT(":SYST:ERR?", "-224,\"Illegal parameter value\"\n");
    EXPECT(":MODe", "");
    EXPECT(":SYST:ERR?", "-109,\"Missing parameter\"\n");
}

// The event status register and the status byte (*ESR?, *STB? in zoyi_scpi.c): each error class sets its bit, *OPC
// sets bit 0, a read clears, *CLS clears all
static void test_status(void) {
    setup();
    CHECK(scpi_esr_take() == 0 && scpi_stb(0xFF) == 0);
    EXPECT(":BOGUS", "");  // -113: a command error
    CHECK(scpi_stb(0) == SCPI_STB_EAV && scpi_stb(SCPI_ESR_CME) == (SCPI_STB_EAV | SCPI_STB_ESB));
    CHECK(scpi_stb(SCPI_ESR_EXE) == SCPI_STB_EAV);  // not enabled: no summary
    CHECK(scpi_esr_take() == SCPI_ESR_CME && scpi_esr_take() == 0);
    EXPECT(":SYST:ERR?", "-113,\"Undefined header\"\n");
    CHECK(scpi_stb(0xFF) == 0);
    scpi_error_push(SCPI_ERR_ILLEGAL_VALUE);
    scpi_error_push(SCPI_ERR_INPUT_OVERRUN);
    scpi_error_push(-410);
    CHECK(scpi_esr_take() == (SCPI_ESR_EXE | SCPI_ESR_DDE | SCPI_ESR_QYE));
    EXPECT("*OPC", "");
    CHECK(scpi_esr_take() == SCPI_ESR_OPC);
    EXPECT("*OPC;:BOGUS", "");
    EXPECT("*CLS", "");
    CHECK(scpi_esr_take() == 0 && scpi_stb(0xFF) == 0);
}

static void test_compound(void) {
    setup();
    SCPI_REGISTER(mode_cmds);
    mode = "OSC";
    EXPECT("*IDN?;:MOD?", "FreeHDS,HDS25S,SER123,0.15.0;OSC\n");
    EXPECT(":MOD AG;:MOD?", "AG\n");
    EXPECT(":CH1:SCAL \"a;b\";:CH2:SCAL?", "CH2\n");
    CHECK(strcmp(last_param, "\"a;b\"") == 0);
    EXPECT(":BOGUS?;*OPC?", "error;1\n");
}

static void test_blocks(void) {
    setup();
    for (size_t i = 0; i < sizeof big; i++) big[i] = (uint8_t)i;
    run(":DATA:WAVE:SCREEN:CH1?");
    CHECK(reply_len == 604 && out.raw && !out.tail_nl);
    CHECK(reply[0] == 0x58 && reply[1] == 0x02 && reply[2] == 0 && reply[3] == 0);  // 600, little-endian
    CHECK(out.ext == big && out.ext_len == 600);  // large data is not copied
    CHECK(memcmp(reply + 4, big, 600) == 0);
    run(":TEST:SMAL?");
    CHECK(reply_len == 6 && memcmp(reply, "\x02\0\0\0ab", 6) == 0 && out.ext == NULL);
    EXPECT(":TEST:IEEE?", "#15hello\n");
    run(":TEST:BIG?");
    CHECK(reply_len == 5 + 600 + 1 && memcmp(reply, "#3600", 5) == 0 && reply[605] == '\n' && out.tail_nl);
    EXPECT(":TEST:SMAL?;*OPC?", "\x02");      // a binary reply must be last: *OPC? is dropped
    CHECK(reply_len == 6);
    EXPECT(":SYST:ERR?", "-223,\"Too much data\"\n");
}

static void test_errors(void) {
    setup();
    EXPECT(":TEST:FLOOD?", "error\n");
    EXPECT(":SYST:ERR?", "-223,\"Too much data\"\n");
    EXPECT(":TEST:FAIL?", "error\n");
    EXPECT(":SYST:ERR?", "-200,\"Execution error\"\n");
    char line[400];
    memset(line, 'A', sizeof line);
    line[sizeof line - 2] = '?';
    line[sizeof line - 1] = '\0';
    EXPECT(line, "error\n");
    EXPECT(":SYST:ERR?", "-363,\"Input buffer overrun\"\n");
    for (int i = 0; i < 12; i++) run(":NOPE");
    for (int i = 0; i < SCPI_ERR_QUEUE - 1; i++) CHECK(scpi_error_pop() == SCPI_ERR_UNDEFINED_HEADER);
    CHECK(scpi_error_pop() == SCPI_ERR_QUEUE_OVERFLOW);
    CHECK(scpi_error_pop() == 0);
    EXPECT("*IDN 5", "");
    EXPECT("*CLS", "");
    EXPECT(":SYST:ERR?", "0,\"No error\"\n");
}

static void test_sci(void) {
    static const double values[] = {0.0, 1.0, -1.0, 2e-5, 0.2, 1.6e-2, 123456.789, 9.99999, 9.5, 0.000099,
                                    1e-12, 3.3e9, 6.02214076e23, 1.0 / 3.0, 2.0 / 3.0, 25e6, 0.1, 1e100};
    for (size_t i = 0; i < sizeof values / sizeof values[0]; i++) {
        for (int d = 0; d <= 6; d++) {
            char want[64];
            snprintf(want, sizeof want, "%.*e", d, values[i]);
            out.len = 0;
            out.overflow = false;
            scpi_out_sci(&out, values[i], d);
            out.buf[out.len] = '\0';
            checks++;
            if (strcmp(out.buf, want) != 0) {
                failures++;
                printf("sci(%g, %d) = %s, want %s\n", values[i], d, out.buf, want);
            }
        }
    }
    out.len = 0;
    scpi_out_sci(&out, 0.0 / 0.0, 3);
    out.buf[out.len] = '\0';
    CHECK(strcmp(out.buf, "9.91e+37") == 0);
    out.len = 0;
    scpi_out_int(&out, -2147483647L - 1);
    out.buf[out.len] = '\0';
    CHECK(strcmp(out.buf, "-2147483648") == 0);
}

static void test_params(void) {
    char tok[16];
    const char *p = " 1.5 , \"a,b\" ,OFF,,x";
    CHECK(scpi_param_next(&p, tok, sizeof tok) && strcmp(tok, "1.5") == 0);
    CHECK(scpi_param_next(&p, tok, sizeof tok) && strcmp(tok, "a,b") == 0);
    CHECK(scpi_param_next(&p, tok, sizeof tok) && strcmp(tok, "OFF") == 0);
    CHECK(scpi_param_next(&p, tok, sizeof tok) && strcmp(tok, "") == 0);
    CHECK(scpi_param_next(&p, tok, sizeof tok) && strcmp(tok, "x") == 0);
    CHECK(!scpi_param_next(&p, tok, sizeof tok));
    p = "waytoolongforthebuffer";
    CHECK(!scpi_param_next(&p, tok, sizeof tok));

    long l;
    CHECK(scpi_param_long("42", &l) && l == 42);
    CHECK(scpi_param_long("-7 ", &l) && l == -7);
    CHECK(!scpi_param_long("4x", &l));
    CHECK(!scpi_param_long("", &l));
    CHECK(!scpi_param_long("99999999999999999999", &l));

    static const char *const nums[] = {"0", "1", "-2.5", "+3e2", "1.5e-3", "0.000099", "123456789.123",
                                       "2e-05", ".5", "7.", "1E+10", "6.02214076e23", "1e-300", "25000000"};
    for (size_t i = 0; i < sizeof nums / sizeof nums[0]; i++) {
        double v = -1, want = strtod(nums[i], NULL);
        CHECK(scpi_param_number(nums[i], &v, NULL));
        checks++;
        if (v != want) {  // exact here; allow none: these are all short decimals
            failures++;
            printf("number(%s) = %.17g, want %.17g\n", nums[i], v, want);
        }
    }
    double v;
    const char *unit;
    CHECK(scpi_param_number("200mV", &v, &unit) && v == 200 && strcmp(unit, "mV") == 0);
    CHECK(scpi_param_number("20 us", &v, &unit) && v == 20 && strcmp(unit, "us") == 0);
    CHECK(scpi_param_number("1e", &v, &unit) && v == 1 && strcmp(unit, "e") == 0);
    CHECK(!scpi_param_number("abc", &v, &unit));
    CHECK(!scpi_param_number("-", &v, &unit));
    CHECK(!scpi_param_number("5V", &v, NULL));

    bool b;
    CHECK(scpi_param_bool("on", &b) && b);
    CHECK(scpi_param_bool("OFF", &b) && !b);
    CHECK(scpi_param_bool("1", &b) && b);
    CHECK(!scpi_param_bool("maybe", &b));
    static const char *const ch[] = {"SINE", "SQUare", "AmpALT", NULL};
    CHECK(scpi_param_choice("squ", ch) == 1);
    CHECK(scpi_param_choice("SQUARE", ch) == 1);
    CHECK(scpi_param_choice("SQ", ch) == -1);
    CHECK(scpi_param_choice("sine", ch) == 0);
}

// Formats a value into a fresh buffer with one of oscfmt's writers
static char fmt_buf[1024];
#define FMT(call)                                                         \
    do {                                                                  \
        scpi_out_t o_ = {.buf = fmt_buf, .cap = sizeof fmt_buf - 1};      \
        scpi_out_t *o = &o_;                                              \
        call;                                                             \
        fmt_buf[o_.len] = '\0';                                           \
    } while (0)
#define EXPECT_FMT(call, want)                                                               \
    do {                                                                                     \
        FMT(call);                                                                           \
        checks++;                                                                            \
        if (strcmp(fmt_buf, want) != 0) {                                                    \
            failures++;                                                                      \
            printf("%s:%d: %s -> \"%s\", want \"%s\"\n", __FILE__, __LINE__, #call, fmt_buf, want); \
        }                                                                                    \
    } while (0)

static void test_oscfmt(void) {
    EXPECT_FMT(stock_rate(o, 25000000), "25MSa/s");  // header at 20 us/div
    EXPECT_FMT(stock_rate(o, 125000000), "125MSa/s");
    EXPECT_FMT(stock_rate(o, 12500000), "12.5MSa/s");
    EXPECT_FMT(stock_rate(o, 2500000), "2.5MSa/s");
    EXPECT_FMT(stock_rate(o, 500000), "500KSa/s");  // stock's strings: capital K (08076020-08076094)
    EXPECT_FMT(stock_rate(o, 50000), "50KSa/s");
    EXPECT_FMT(stock_rate(o, 999), "999Sa/s");
    // Stock's :TRIGger:SINGle:EDGe:LEVel? and header "Level" (emulated, 2026-11-30): three
    // significant digits from microvolts, none after the point from 100 units
    static const struct { long long uv; const char *text; } levels[] = {
        {1400000, "1.40V"}, {480000, "480mV"}, {248000, "248mV"}, {-1250000, "-1.25V"}, {0, "0.00mV"},
        {400, "0.40mV"}, {800, "0.80mV"}, {2800, "2.80mV"}, {8800, "8.80mV"}, {9600, "9.60mV"}, {10000, "10.0mV"},
        {10400, "10.4mV"}, {20000, "20.0mV"}, {80000, "80.0mV"}, {96000, "96.0mV"}, {400000, "400mV"},
        {800000, "800mV"}, {900000, "900mV"}, {2000000, "2.00V"}, {2800000, "2.80V"}, {3200000, "3.20V"},
        {12000000, "12.0V"}, {36000000, "36.0V"}, {40000000, "40.0V"}, {-2800, "-2.80mV"},
        {4000000000LL, "4000V"}, {40000000000LL, "40000V"}, {-40000000000LL, "-40000V"},  // 100X and 1000X: still volts
    };
    for (unsigned i = 0; i < sizeof levels / sizeof levels[0]; i++) {
        EXPECT_FMT(stock_level(o, levels[i].uv), levels[i].text);
    }

    double v;
    CHECK(oscfmt_parse("200us", "s", &v) && v == 200 * 1e-6);
    CHECK(oscfmt_parse("200US", "s", &v) && v == 200 * 1e-6);
    CHECK(oscfmt_parse("1ms", "s", &v) && v == 1e-3);
    CHECK(oscfmt_parse("2e-05", "s", &v) && v == 2e-5);  // stock's own reply format
    CHECK(oscfmt_parse("5 ns", "s", &v) && v == 5e-9);
    CHECK(oscfmt_parse("20\xC2\xB5s", "s", &v) && oscfmt_round(v * 1e9) == 20000);
    CHECK(oscfmt_parse("500mV", "V", &v) && v == 500 * 1e-3);
    CHECK(oscfmt_parse("1.4v", "V", &v) && v == 1.4);
    CHECK(oscfmt_parse("0.5", "V", &v) && v == 0.5);
    CHECK(oscfmt_parse("2V", "V", &v) && v == 2);
    CHECK(oscfmt_parse("250mv", "V", &v) && oscfmt_round(v * 1e3) == 250);
    CHECK(!oscfmt_parse("500mA", "V", &v));
    CHECK(!oscfmt_parse("1Vx", "V", &v));
    CHECK(!oscfmt_parse("fast", "s", &v));
    CHECK(!oscfmt_parse("5\xC2", "s", &v));
    CHECK(oscfmt_round(4.9999) == 5 && oscfmt_round(-2.5) == -3 && oscfmt_round(0.2) == 0);
    CHECK(oscfmt_parse("1e30", "s", &v) && oscfmt_round(v * 1e9) == 2000000000L);  // no overflow
    CHECK(oscfmt_round(-1e300) == -2000000000L && oscfmt_round(0.0 / 0.0) == 2000000000L);
}

// Stock's replies in emulation (tools/re/fpgasweep.py --set) with these register answers at 1 ms/div, 1 V/div
static void test_measure(void) {
    struct scope_meas m = {
        .on = true, .max = 0x30, .min = -16, .vamp = 0x20, .avg_sum = 6000, .rms_sum = 24000,
        .periods = 5, .span = 1000, .pw_sum = 100, .pw_n = 2, .nw_sum = 200, .nw_n = 4,
        .rt_sum = 10, .rt_n = 1, .ft_sum = 20, .ft_n = 2, .pos = 0, .mv = 1000, .rate_hz = 500000, .values = 600,
    };
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_MAX, &m), "1.9200e+00");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_MIN, &m), "-6.4000e-01");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_PKPK, &m), "2.5600e+00");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_VAMP, &m), "1.2800e+00");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_AVERAGE, &m), "4.0000e-01");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_RMS, &m), "2.5300e-01");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &m), " 2.5000e+03");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_PERIOD, &m), " 4.0000e+08");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_PWIDTH, &m), " 1.0000e+08");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_NWIDTH, &m), " 1.0000e+08");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_RTIME, &m), " 2.0000e+07");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FTIME, &m), " 2.0000e+07");
    // protocol.md: 1 kHz loopback gave FREQuency " 9.9940e+02", PERiod " 1.0000e+09"
    m.periods = 16;
    m.span = 8005;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &m), " 9.9940e+02");
    m.span = 8000;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_PERIOD, &m), " 1.0000e+09");
    m.pos = 25;  // +1 div: levels relative to the position
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_MAX, &m), "9.2000e-01");
    m.max = 120;  // above the screen
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_MAX, &m), ">3.0000e+00");
    double v;
    char flag;
    CHECK(oscfmt_measure_value(OSCFMT_MAX, &m, &v, &flag) && flag == '>' && v > 2.99 && v < 3.01);
    CHECK(oscfmt_measure_value(OSCFMT_PERIOD, &m, &v, &flag) && !flag && v > 0.99e9 && v < 1.01e9);  // ps
    m.periods = 0;  // no signal: stock's replies with all-zero registers (sweep-readout.txt)
    m.pw_n = 0;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &m), "  ?");
    CHECK(!oscfmt_measure_value(OSCFMT_FREQ, &m, &v, &flag));
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_PERIOD, &m), "  ?");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_PWIDTH, &m), "  ?");
    m.max = 0x30;  // probe 10X: scope_measure hands the V/div at the tip, so every voltage scales (protocol.md)
    m.pos = 0;
    m.mv = 10000;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_MAX, &m), "1.9200e+01");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_PKPK, &m), "2.5600e+01");
    m.mv = 10000000;  // 1000X at 10 V/div: 10 kV/div at the tip, 4 div = 40 kV
    m.max = 101;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_MAX, &m), ">4.0000e+04");
    m.max = 50;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_MAX, &m), "2.0000e+04");
    // 40 MHz at 20 ns/div, read on the scope: periods 17 and span 526 are in interpolated samples (250 MS/s x 5);
    // plain 250 MS/s gave 8.08 MHz. The same pair flickered as 9 / 526.
    struct scope_meas fast = {.on = true, .max = 19, .min = -22, .mv = 500, .periods = 17, .span = 526,
                              .rate_hz = 1.25e9, .values = 300};
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &fast), " 4.0400e+07");
    fast.periods = 9;  // the flicker: 4.3 MHz at 1.25 GS/s is no frequency anyone sent; the screen's period decides
    fast.scr_hz = 39.99e6;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &fast), " 3.9990e+07");
    fast.periods = 2;  // 5 ns/div: 2 periods in 250 samples at 5 GS/s
    fast.span = 250;
    fast.rate_hz = 5e9;
    fast.scr_hz = 0;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &fast), " 4.0000e+07");
    fast.scr_hz = 40.6e6;  // within 15 %: the counter's value stands
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &fast), " 4.0000e+07");
    fast.periods = 0;  // no counter value: the screen's
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_PERIOD, &fast), " 2.4630e+04");
    // The `~` mark on the screen (oscfmt_freq_unsure); the SCPI replies above stay plain numbers
    struct scope_meas u = {.on = true, .max = 19, .min = -22, .mv = 500, .periods = 17, .span = 526, .rate_hz = 1.25e9,
                           .values = 300};
    CHECK(!oscfmt_freq_unsure(&u));  // no screen period, no read counts: nothing to doubt
    u.scr_hz = 40.6e6;
    CHECK(!oscfmt_freq_unsure(&u));  // the counter and the screen agree (within 15 %)
    u.periods = 9;
    u.scr_hz = 39.99e6;
    CHECK(oscfmt_freq_unsure(&u));  // they disagree: the screen's value is shown, marked
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &u), " 3.9990e+07");  // and SCPI still gives the plain number
    u.scr_hz = 0;
    u.periods = 17;
    u.ctr_reads = 5;
    u.ctr_group = 2;
    CHECK(oscfmt_freq_unsure(&u));  // 2 of 5 agree, no screen period: no majority
    u.ctr_group = 3;
    CHECK(!oscfmt_freq_unsure(&u));  // 3 of 5 is a majority
    u.ctr_reads = 3;
    u.ctr_group = 1;
    CHECK(oscfmt_freq_unsure(&u));  // 1 of 3
    u.ctr_group = 2;
    CHECK(!oscfmt_freq_unsure(&u));  // 2 of 3
    u.ctr_group = 1;
    u.scr_hz = 40.4e6;
    CHECK(!oscfmt_freq_unsure(&u));  // no majority, but the screen's period backs the counter up
    u.scr_hz = 0;
    u.periods = 0;  // no counter value at all
    CHECK(!oscfmt_freq_unsure(&u));  // no counter value: not this rule
    u.scr_hz = 1e6;
    CHECK(!oscfmt_freq_unsure(&u));  // the screen's value alone is not marked
    // 30 MHz, the front end's reach: 5 us/div at 125 MS/s (1800 periods, span 7500), 200 ns/div at 250 MS/s where the
    // counter's pair flickers and the screen's period decides (4.17 columns)
    struct scope_meas f30 = {.on = true, .max = 20, .min = -20, .mv = 500, .periods = 1800, .span = 7500,
                             .rate_hz = 125e6, .values = 600};
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &f30), " 3.0000e+07");
    f30.rate_hz = 250e6;
    f30.periods = 72;
    f30.span = 600;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &f30), " 3.0000e+07");
    f30.periods = 36;  // the flicker: 15 MHz
    f30.scr_hz = 30.04e6;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &f30), " 3.0040e+07");
    // No frequency cap, but more than one period in two samples can't have been counted: 31.25 MHz at 62.5 MS/s
    struct scope_meas slow = {.on = true, .max = 20, .min = -20, .mv = 500, .periods = 3600, .span = 7500,
                              .rate_hz = 62.5e6, .values = 600};
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &slow), " 3.0000e+07");
    slow.span = 7000;  // 32.1 MHz
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &slow), "  ?");
    slow.rate_hz = 250e6;  // 100 MHz at 250 MS/s, 2.5 samples a period: shown
    slow.periods = 3000;
    slow.span = 7500;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &slow), " 1.0000e+08");
    fast.rate_hz = 500000;  // 60 MHz claimed at 500 kS/s can't have been counted
    fast.scr_hz = 0;
    fast.periods = 120;
    fast.span = 1;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &fast), "  ?");
    struct scope_meas zero = {.on = true, .mv = 1000, .rate_hz = 500000, .values = 600};
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_PKPK, &zero), "0.0000e+00");
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_RMS, &zero), "0.0000e+00");
    zero.on = false;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_MAX, &zero), "OFF");

    // The gate counter (2026-12-01): whole cycles over 125 MHz ticks wins over the period counter and the screen, at any
    // timebase; 2 cycles in exactly 2^26 ticks is its no-signal reply. 1 MHz at 1 ms/div aliases in the samples.
    struct scope_meas g = {.on = true, .mv = 1000, .periods = 5, .span = 1000, .rate_hz = 500000, .values = 600,
                           .scr_hz = 1234, .gate_cycles = 67109, .gate_ticks = 8388625};
    double hz;
    const char *quality;
    unsigned group;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &g), " 1.0000e+06");
    CHECK(!oscfmt_freq_unsure(&g) && oscfmt_gate_hz(&g, &hz) && hz > 999999.9 && hz < 1000000.1);
    CHECK(oscfmt_counter(&g, &hz, &quality, &group) && strcmp(quality, "CLEAN") == 0 && group == 1);
    g.gate_cycles = 2;  // 20 Hz: two cycles in 100 ms
    g.gate_ticks = 12500000;
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &g), " 2.0000e+01");
    g.gate_ticks = SCOPE_GATE_TIMEOUT;  // no signal: the period counter's 2.5 kHz and its screen check again
    CHECK(!oscfmt_gate_hz(&g, &hz));
    EXPECT_FMT(oscfmt_measure(o, OSCFMT_FREQ, &g), " 1.2340e+03");
    // Duty: positive width over both widths (samples), else over the counter's period
    struct scope_meas d = {.on = true, .mv = 1000, .rate_hz = 500000, .values = 600, .pw_sum = 50, .pw_n = 2,
                           .nw_sum = 150, .nw_n = 2};
    CHECK(oscfmt_measure_value(OSCFMT_DUTY, &d, &v, &flag) && v > 24.99 && v < 25.01);
    d.nw_n = 0;  // no negative width: 25 samples at 500 kS/s = 50 us of a 4 kHz period (gate) = 20 %
    d.gate_cycles = 400;
    d.gate_ticks = 12500000;
    CHECK(oscfmt_measure_value(OSCFMT_DUTY, &d, &v, &flag) && v > 19.99 && v < 20.01);
    d.gate_cycles = 0;
    CHECK(!oscfmt_measure_value(OSCFMT_DUTY, &d, &v, &flag));
}

int main(void) {
    test_oscfmt();
    test_measure();
    test_basics();
    test_mnemonics();
    test_suffix();
    test_mode();
    test_status();
    test_compound();
    test_blocks();
    test_errors();
    test_sci();
    test_params();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
