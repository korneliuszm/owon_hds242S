// Host test of src/gen_scpi.c (OpenOSC's SOURce and OUTPut forms) against a fake gen.c below.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gen.h"
#include "gen_scpi.h"
#include "genuser.h"
#include "scpi.h"
#include "scpi_chan.h"

static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

// --- fake gen.c ---------------------------------------------------------------------------------------------

static enum gen_shape shape = GEN_SINE;
static bool on;
static int duty = 50, sym = 100;
static double freq = 1000;
static long amp_mv = 1000, off_mv;
static long uart_baud;

bool gen_select_shape(enum gen_shape s) {
    shape = s;
    return true;
}
enum gen_shape gen_shape_now(void) { return shape; }
bool gen_set_symmetry(int pct) {
    if (pct < 0 || pct > 100) return false;
    sym = pct;
    return true;
}
int gen_symmetry(void) { return sym; }
static unsigned load;
bool gen_set_load(unsigned ohm) {
    if (ohm != 0 && ohm != 50) return false;
    load = ohm;
    return true;
}
unsigned gen_load_ohm(void) { return load; }
static int arb;
static bool user;
static double srate = 1024000;
bool gen_set_arb(int w) {
    if (w < 0 || w > 13) return false;
    arb = w;
    user = false;
    return true;
}
int gen_arb(void) { return arb; }
bool gen_set_user(void) {
    if (!genuser_points()) return false;
    user = true;
    return true;
}
bool gen_user(void) { return user; }
void gen_user_loaded(void) { user = true; }
bool gen_set_srate(double sps) {
    if (!genuser_rate_ok(sps)) return false;
    srate = sps;
    return true;
}
uint32_t gen_srate(void) { return (uint32_t)srate; }
bool gen_uart(const char *text, long baud) {
    uart_baud = baud;
    return text[0] && baud >= 300;
}
bool gen_set_duty(int pct) {
    if (pct < 1 || pct > 99) return false;
    duty = pct;
    return true;
}
int gen_duty(void) { return duty; }
static struct gentime times[2] = {{9000, GENTIME_MS}, {1000, GENTIME_MS}};
bool gen_set_time(bool high, struct gentime t) { return gentime_ok(t) && (times[high] = t, true); }
struct gentime gen_time(bool high) { return times[high]; }
bool gen_set_freq(double hz) {
    if (hz <= 0 || hz > 25e6) return false;
    freq = hz;
    return true;
}
bool gen_set_amplitude(long mv) {
    if (mv < 10 || mv > 5000) return false;
    amp_mv = mv;
    return true;
}
bool gen_set_offset(long mv) {
    off_mv = mv;
    return true;
}
void gen_output(bool o) { on = o; }
bool gen_is_on(void) { return on; }
static int lent;
int gen_lent(void) { return lent; }
static bool present = true;
bool gen_present(void) { return present; }
double gen_freq(void) { return freq; }
static bool user_plays(void) { return shape == GEN_ARB && user; }
double gen_out_freq(void) {
    if (shape == GEN_TIMED) return 1e9 / (double)(gentime_ns(times[0]) + gentime_ns(times[1]));
    return user_plays() ? srate / genuser_points() : freq;
}
bool gen_set_out_freq(double hz) {  // as gen.c's
    if (!user_plays()) return gen_set_freq(hz);
    double r = hz * genuser_points();
    return r > 0 && r < 4294967295.0 && gen_set_srate((double)(uint32_t)(r + 0.5));
}
long gen_amplitude_mv(void) { return amp_mv; }
long gen_offset_mv(void) { return off_mv; }

// --- SCPI ----------------------------------------------------------------------------------------------------

static char buf[256];
static scpi_out_t out = {.buf = buf, .cap = sizeof buf};
static char reply[300];

static const char *run(const char *line) {
    static char lb[SCPI_LINE_MAX + 1];
    size_t n = strlen(line);
    reply[0] = 0;
    memcpy(lb, line, n + 1);
    if (scpi_execute(lb, n, &out)) {
        memcpy(reply, out.buf, out.len);
        reply[out.len] = 0;
    }
    return reply;
}

static bool expect(const char *line, const char *want) {
    const char *got = run(line);
    if (strcmp(got, want) == 0) return true;
    printf("  %s: \"%s\", want \"%s\"\n", line, got, want);
    return false;
}

static int err_of(const char *line) {
    run("*CLS");
    run(line);
    return scpi_error_pop();
}

// --- OpenOSC's arbitrary waveform (docs/AWG.md) through a USB link (scpi_chan.c), as Fyfar's panel sends it ----

static uint8_t chan_buf[SCPI_LINE_MAX + 64];
static struct scpi_chan ch;
static uint8_t replies[8][2200];
static size_t reply_len[8];
static unsigned nreplies;

static void take_reply(void) {
    if (nreplies >= 8) return;
    uint8_t *r = replies[nreplies];
    memcpy(r, out.buf, out.len);
    size_t n = out.len;
    if (out.ext) {
        memcpy(r + n, out.ext, out.ext_len);
        n += out.ext_len;
        if (out.tail_nl) r[n++] = '\n';
    }
    reply_len[nreplies++] = n;
}

// The bytes as the host writes them: 64-byte packets while the endpoint takes them, every reply collected
static void usb_send(const void *s, size_t n) {
    size_t sent = 0;
    nreplies = 0;
    for (unsigned guard = 0; guard < 2000 && sent < n; guard++) {
        while (sent < n && !ch.ready) {
            size_t k = n - sent < ch.mps ? n - sent : ch.mps;
            chan_rx(&ch, (const uint8_t *)s + sent, k);
            sent += k;
        }
        bool rearm = false;
        while (ch.ready && !rearm) {
            if (chan_step(&ch, &out, &rearm)) take_reply();
            else ch.ready = false;
        }
    }
    CHECK(sent == n);
}

static size_t block_line(uint8_t *b, const char *head, const unsigned *codes, unsigned n) {
    size_t at = (size_t)snprintf((char *)b, 64, "%s #%u%u", head, n * 2 >= 1000 ? 4U : n * 2 >= 100 ? 3U : n * 2 >= 10 ? 2U : 1U, n * 2);
    for (unsigned i = 0; i < n; i++) {
        b[at++] = (uint8_t)codes[i];
        b[at++] = (uint8_t)(codes[i] >> 8);
    }
    b[at++] = '\n';
    return at;
}

static void arbitrary(void) {
    chan_init(&ch, chan_buf, sizeof chan_buf, 64);
    chan_block_cmd(&gen_scpi_arb_block);

    // none loaded: OpenOSC's empty replies; User can't be picked
    CHECK(expect("SOUR:ARB:POIN?", "0\n") && expect("SOUR:ARB:SOUR?", "NONE\n") && expect("SOUR:ARB:DATA?", "#10\n"));
    CHECK(expect("SOUR:ARB:SRAT?", "1024000\n"));
    CHECK(err_of("SOUR:ARB:WAVE USER") == -221 && !user);

    // the rate: whole S/s, 1 to 20 MS/s (-222); POIN and SOUR are queries
    CHECK(err_of("SOUR:ARB:SRAT 20000") == 0 && expect("SOURce:ARBitrary:SRATe?", "20000\n"));
    CHECK(err_of("SOUR:ARB:SRAT 0") == -222 && err_of("SOUR:ARB:SRAT 20000001") == -222);
    CHECK(err_of("SOUR:ARB:SRAT 1.5") == -222 && err_of("SOUR:ARB:SRAT x") == SCPI_ERR_DATA_TYPE);
    CHECK(err_of("SOUR:ARB:SRAT 2e7") == 0 && err_of("SOUR:ARB:SRAT 20000") == 0 && srate == 20000);
    CHECK(err_of("SOUR:ARB:POIN 5") == SCPI_ERR_UNDEFINED_HEADER && err_of("SOUR:ARB:SOUR REM") == SCPI_ERR_UNDEFINED_HEADER);

    // a line (USART0) can't carry the block: -168; another argument -104; none -109
    CHECK(err_of("SOUR:ARB:DATA #14abcd") == CHAN_ERR_BLOCK_NOT_ALLOWED && genuser_points() == 0);
    CHECK(err_of("SOUR:ARB:DATA 5") == SCPI_ERR_DATA_TYPE && err_of("SOUR:ARB:DATA") == SCPI_ERR_MISSING_PARAM);

    // the panel's upload (openosc-panel uploadArb, ctl): one write, the block among the lines
    static uint8_t msg[2400];
    unsigned ramp[20];
    for (unsigned i = 0; i < 20; i++) ramp[i] = (i * 4095 + 9) / 19;
    shape = GEN_SINE;
    on = true;
    size_t n = 0;
    const char *pre = "*CLS\nOUTP OFF\nSOUR:ARB:SRAT 20000\n";
    memcpy(msg, pre, strlen(pre));
    n += strlen(pre);
    n += block_line(msg + n, "SOUR:ARB:DATA", ramp, 20);
    const char *post = "SOUR:FUNC ARBitrary\nSYST:ERR?\n";
    memcpy(msg + n, post, strlen(post));
    n += strlen(post);
    usb_send(msg, n);
    CHECK(nreplies == 1 && reply_len[0] == 13 && memcmp(replies[0], "0,\"No error\"\n", 13) == 0);
    CHECK(!on && shape == GEN_ARB && user && genuser_points() == 20);
    CHECK(expect("SOUR:ARB:POIN?", "20\n") && expect("SOUR:ARB:SOUR?", "REM\n") && expect("SOUR:FUNC?", "ARB\n"));
    CHECK(expect("SOUR:ARB:WAVE?", "USER\n") && expect("SOUR:FREQ?", "1.000000e+03\n"));  // 20000 / 20

    // SOUR:ARB:DATA? gives the codes as loaded, the same block
    usb_send("SOUR:ARB:DATA?\n", 15);
    CHECK(nreplies == 1 && reply_len[0] == 4 + 40 + 1 && memcmp(replies[0], "#240", 4) == 0);
    CHECK(memcmp(replies[0] + 4, msg + strlen(pre) + 18, 40) == 0 && replies[0][44] == '\n');

    // under the table SOUR:FREQ sets the rate: round(f x points); out of the rate's range -222
    CHECK(err_of("SOUR:FREQ 500") == 0 && srate == 10000 && freq == 2e6);
    CHECK(err_of("SOUR:FREQ 2MHz") == -222 && srate == 10000);

    // a bad code (-222) or a wrong count (-223) leaves the ramp; the error comes at the block's line
    unsigned bad[4] = {0, 4096, 1, 2};
    n = block_line(msg, "SOUR:ARB:DATA", bad, 4);
    memcpy(msg + n, "SYST:ERR?\n", 10);
    usb_send(msg, n + 10);
    CHECK(nreplies == 1 && memcmp(replies[0], "-222,", 5) == 0 && genuser_points() == 20);
    static unsigned many[1025];
    n = block_line(msg, "SOUR:ARB:DATA", many, 1025);
    memcpy(msg + n, "SYST:ERR?\n", 10);
    usb_send(msg, n + 10);
    CHECK(nreplies == 1 && memcmp(replies[0], "-223,", 5) == 0 && genuser_points() == 20);

    // 1024 points, the most: DATA? sends them from where they lie (2048 bytes, more than the reply buffer)
    for (unsigned i = 0; i < 1024; i++) many[i] = i * 4;
    n = block_line(msg, ":SOURce:ARBitrary:DATA", many, 1024);
    memcpy(msg + n, "SOUR:ARB:POIN?\n", 15);
    usb_send(msg, n + 15);
    CHECK(nreplies == 1 && strncmp((char *)replies[0], "1024\n", 5) == 0);
    usb_send("SOUR:ARB:DATA?\n", 15);
    CHECK(nreplies == 1 && reply_len[0] == 6 + 2048 + 1 && memcmp(replies[0], "#42048", 6) == 0);
    CHECK(replies[0][6 + 2 * 1023] == (uint8_t)(1023 * 4) && replies[0][6 + 2 * 1023 + 1] == (1023 * 4) >> 8);

    // the library again by its name; the table stays for User
    CHECK(err_of("SOUR:ARB:WAVE SINC") == 0 && !user && arb == 6 && expect("SOUR:FREQ?", "2.000000e+06\n"));
    CHECK(err_of("SOUR:ARB:WAVE USER") == 0 && user && genuser_points() == 1024);
    chan_block_cmd(NULL);
}

int main(void) {
    scpi_init("0", "t");
    gen_scpi_register();

    // shapes: OpenOSC's words; a shape leaves the output alone
    CHECK(expect("SOUR:FUNC?", "SIN\n"));
    CHECK(err_of("SOUR:FUNC SQU") == 0 && shape == GEN_SQUARE && !on);
    CHECK(expect("SOUR:FUNC?", "SQU\n"));
    CHECK(err_of("SOUR:FUNC PULS") == 0 && shape == GEN_PULSE);
    CHECK(expect("SOUR:FUNC?", "PULS\n"));
    CHECK(err_of("SOURce:FUNCtion SINusoid") == 0 && shape == GEN_SINE);
    CHECK(err_of("SOUR:FUNC RAMP") == 0 && shape == GEN_RAMP);
    CHECK(err_of("SOUR:FUNC TRIangle") == 0 && shape == GEN_TRI && !on);  // the panel's curve tracer
    CHECK(expect("SOUR:FUNC?", "TRI\n"));
    CHECK(err_of("SOUR:FUNC HALF") == -241 && err_of("SOUR:FUNC POS") == -241 && shape == GEN_TRI);  // not built here
    CHECK(err_of("SOUR:FUNC ARB") == 0 && shape == GEN_ARB);  // the library shape
    CHECK(expect("SOUR:FUNC?", "ARB\n"));
    CHECK(expect("SOUR:ARB:WAVE?", "STAIRUP\n"));
    CHECK(err_of("SOUR:ARB:WAVE sinc") == 0 && arb == 6);
    CHECK(expect("SOURce:ARBitrary:WAVE?", "SINC\n"));
    CHECK(err_of("SOUR:ARB:WAVE BESSELY") == 0 && arb == 13);
    CHECK(err_of("SOUR:ARB:WAVE NOISE") == SCPI_ERR_ILLEGAL_VALUE && arb == 13);
    CHECK(err_of("SOUR:ARB:WAVE") == SCPI_ERR_MISSING_PARAM);
    CHECK(err_of("SOUR:FUNC RAMP") == 0 && shape == GEN_RAMP);
    CHECK(err_of("SOUR:FUNC NOISE") == SCPI_ERR_ILLEGAL_VALUE);
    CHECK(err_of("SOUR:FUNC") == SCPI_ERR_MISSING_PARAM);

    // frequency, amplitude (Vpp), offset; out of range -222
    CHECK(err_of("SOUR:FREQ 2500") == 0 && freq == 2500);
    CHECK(expect("SOUR:FREQ?", "2.500000e+03\n"));
    CHECK(err_of("SOUR:FREQ 2kHz") == 0 && freq == 2000);
    CHECK(err_of("SOUR:FREQ 2MHz") == 0 && freq == 2e6);  // SCPI: MHZ is mega, not milli
    CHECK(err_of("SOUR:FREQ 26000000") == -222);
    CHECK(err_of("SOUR:FREQ x") == SCPI_ERR_DATA_TYPE);
    CHECK(err_of("SOUR:VOLT 2") == 0 && amp_mv == 2000);
    CHECK(err_of("SOUR:VOLT 500mV") == 0 && amp_mv == 500);
    CHECK(expect("SOUR:VOLT?", "5.000000e-01\n"));
    CHECK(err_of("SOUR:VOLT 9") == -222);
    CHECK(err_of("SOUR:VOLT:OFFS -0.25") == 0 && off_mv == -250);
    CHECK(expect("SOUR:VOLT:OFFS?", "-2.500000e-01\n"));

    // the load the figures are at: 50 ohm or High-Z (INFinity); another number -222
    CHECK(expect("OUTP:LOAD?", "INF\n"));
    CHECK(err_of("OUTP:LOAD 50") == 0 && load == 50);
    CHECK(expect("OUTP:LOAD?", "50\n"));
    CHECK(err_of("OUTPut:LOAD INFinity") == 0 && load == 0);
    CHECK(err_of("OUTP:LOAD 75") == -222 && load == 0);
    CHECK(err_of("OUTP:LOAD x") == SCPI_ERR_DATA_TYPE);
    CHECK(err_of("OUTP:LOAD") == SCPI_ERR_MISSING_PARAM);

    // duty (pulse), symmetry (ramp), the UART source
    CHECK(err_of("SOUR:PULS:DCYC 25") == 0 && duty == 25);
    CHECK(expect("SOUR:PULS:DCYC?", "25\n"));
    CHECK(err_of("SOUR:PULS:DCYC 100") == -222);
    CHECK(err_of("SOUR:RAMP:SYMM 50") == 0 && sym == 50);
    CHECK(expect("SOUR:RAMP:SYMM?", "50\n"));
    CHECK(err_of("SOUR:UART 9600,\"hi\"") == 0 && uart_baud == 9600);
    CHECK(err_of("SOUR:UART 9600") == SCPI_ERR_MISSING_PARAM);

    // the timed pulse: seconds, kept in the unit they read best in
    CHECK(err_of("SOUR:FUNC TIM") == 0 && shape == GEN_TIMED && expect("SOUR:FUNC?", "TIM\n"));
    static const struct {
        const char *arg, *reply;
        struct gentime t;
    } tm[] = {{"1", "1.000000e+00", {1000, GENTIME_S}}, {"29s", "2.900000e+01", {29000, GENTIME_S}},
              {"1ms", "1.000000e-03", {1000, GENTIME_MS}}, {"0.25", "2.500000e-01", {250000, GENTIME_MS}},
              {"1.5s", "1.500000e+00", {1500, GENTIME_S}}, {"1.0005", "1.000500e+00", {1000500, GENTIME_MS}},
              {"12.345us", "1.234500e-05", {12345, GENTIME_US}}, {"0.000001", "1.000000e-06", {1000, GENTIME_US}},
              {"9999.999", "9.999999e+03", {9999999, GENTIME_S}}, {"1234.5678", "1.234568e+03", {1234568, GENTIME_S}},
              {"20.0001234", "2.000000e+01", {20000, GENTIME_S}}};
    for (unsigned i = 0; i < sizeof tm / sizeof tm[0]; i++) {
        char cmd[48], want[24];
        snprintf(cmd, sizeof cmd, "SOUR:TIM:HIGH %s", tm[i].arg);
        snprintf(want, sizeof want, "%s\n", tm[i].reply);
        CHECK(err_of(cmd) == 0 && expect("SOUR:TIM:HIGH?", want));
        CHECK(times[true].milli == tm[i].t.milli && times[true].unit == tm[i].t.unit);
    }
    CHECK(err_of("SOUR:TIM:HIGH 1") == 0 && err_of("SOUR:TIM:LOW 29") == 0 && expect("SOUR:TIM:LOW?", "2.900000e+01\n"));
    CHECK(expect("SOUR:FREQ?", "3.333333e-02\n") && err_of("SOUR:FREQ 50") == -221);  // its times set it
    CHECK(err_of("SOUR:TIM:LOW 0") == -222 && err_of("SOUR:TIM:LOW 900ns") == -222 && err_of("SOUR:TIM:LOW -1") == -222 &&
          err_of("SOUR:TIM:LOW 10000") == -222 && err_of("SOUR:TIM:LOW 5V") == SCPI_ERR_DATA_TYPE &&
          err_of("SOUR:TIM:LOW") == SCPI_ERR_MISSING_PARAM && times[false].milli == 29000);
    CHECK(err_of("SOUR:FUNC SIN") == 0);

    // the output, and its power-up state (always off here)
    CHECK(expect("OUTP?", "0\n"));
    CHECK(err_of("OUTP ON") == 0 && on);
    CHECK(expect("OUTP?", "1\n"));
    CHECK(err_of("OUTPut 0") == 0 && !on);
    CHECK(err_of("OUTP maybe") == SCPI_ERR_DATA_TYPE);
    present = false;  // a model without the generator: it can't be turned on, off is fine
    CHECK(err_of("OUTP ON") == -241 && !on && err_of("OUTP OFF") == 0);
    uart_baud = 0;
    CHECK(err_of("SOUR:UART 9600,\"hi\"") == -241 && uart_baud == 0);
    present = true;
    CHECK(expect("OUTP:STAR?", "OFF\n"));
    CHECK(err_of("OUTP:STAR OFF") == 0);
    CHECK(err_of("OUTP:STAR REST") == -241);

    // the ZT703S's level and drive nodes: not this model's, NAN and -241 as OpenOSC on its other model (zoyi_gui asks)
    // (SOUR:FUNC:MODE?, the sweep and burst program, with them: OpenOSC 3092742f)
    static const char *const zt[] = {"SOUR:LEV:PROF?", "SOUR:LEV:LOW?", "SOUR:LEV:HIGH?", "SOUR:LEV:PATH?", "SOUR:SQU:DRIV?",
                                     "SOUR:FUNC:MODE?"};
    for (unsigned i = 0; i < sizeof zt / sizeof zt[0]; i++) {
        run("*CLS");
        CHECK(expect(zt[i], "NAN\n") && scpi_error_pop() == -241);
    }
    CHECK(err_of("SOUR:LEV:PROF DED") == -241 && err_of("SOUR:SQU:DRIV PWM") == -241);
    CHECK(err_of("SOUR:FUNC:MODE LIN") == -241);
    // the Owon forms are gone
    CHECK(expect(":FUNC?", "error\n"));
    CHECK(err_of(":CHAN ON") == SCPI_ERR_UNDEFINED_HEADER && !on);

    arbitrary();
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
