// The UART trigger (sertrig.c, scope.c, scope_hw_fh.c, decode_scpi.c, set over SCPI) on our gateware's Verilated core:
// frames on a line into the ADC, triggers on a byte, its comparisons, the Nth frame after a silence, wrong parity and
// stop bits, and the decoder reading that frame at the trigger; both polarities, both channels and the interleaved
// record; the baud rate Auto finds, and the edge meanwhile; what is written and when; another kind afterwards; and an
// image without it, which refuses.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "decode_scpi.h"
#include "deepread.h"
#include "gw_model.h"
#include "keyev.h"
#include "keys.h"
#include "modes.h"
#include "osc_scpi.h"
#include "res.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_priv.h"
#include "scpi.h"
#include "sertrig.h"
#include "timebase.h"
#include "trigout.h"
#include "uart_scpi.h"
#include "usb.h"
#include "zoyi_scpi.h"

uint8_t rec_image[0x674];  // zeroed: scope.c's fallbacks
static int failures, checks;

#define CHECK(cond, ...)                                                    \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed", __FILE__, __LINE__, #cond);   \
            printf(" " __VA_ARGS__);                                        \
            printf("\n");                                                   \
        }                                                                   \
    } while (0)

static bool older;        // FEATURES reads without the UART trigger
static unsigned setups;   // writes to TRG_SERIAL
static uint8_t last_reg;  // the trigger's register written last before the start
uint16_t fpga_read(uint8_t index) { return index == 0x0F && older ? gw_read(index) & 0x3FFU : gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) {
    if (older) CHECK(index != 0x3F && !(index == 0x30 && (value >> 4 & 7) == 7));
    if (index == 0x3F) setups++;
    if (index >= 0x30 && index <= 0x3F) last_reg = index;
    gw_write(index, value);
}
uint32_t board_millis(void) { return gw_millis(); }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) {
    if (!getenv("GW_DEBUG")) return;
    va_list ap;
    va_start(ap, fmt);
    printf("  log: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

// What the SCPI layer needs around it, as test_gw_trgout.c has it
bool res_acq_may_hold(void) { return true; }
uint16_t keys_code(void) { return KEYS_IDLE; }
void uart_link_poll(void) { gw_run_us(1); }
enum app_mode modes_current(void) { return MODE_SCOPE; }
bool modes_set(enum app_mode m, uint32_t now) { return (void)now, m == MODE_SCOPE; }
void modes_scope_run(bool run) { scope_run(run); }
bool usb_tx_busy(void) { return false; }
void dlog_app_register(void) {}
bool dlog_app_on(void) { return false; }
void mb_register(void) {}
int keyev_by_name(const char *n) { return (void)n, 0; }
bool uart_scpi_active(void) { return false; }
enum trigout_err trigout_source_gen(void) { return TRIGOUT_NONE; }

// ---- the line: frames one after the other, round and round, on CH1 (CH2: its inverse) ----

struct frame {
    uint8_t value;
    bool bad_parity, bad_stop;
    unsigned gap;  // idle bits after its stop bit
};
static struct line {
    const struct frame *f;
    unsigned n, bits, parity;  // 0 none, 1 odd, 2 even
    double bit;                // clocks
    bool low;                  // idles low
} line;

// Bit K of a frame, the idle level 1: start, data LSB first, parity, stop, then the gap
static int bit_of(const struct frame *f, unsigned k) {
    if (k == 0) return 0;
    if (k <= line.bits) return f->value >> (k - 1) & 1;
    if (line.parity && k == line.bits + 1) {
        unsigned ones = (unsigned)__builtin_popcount(f->value) & 1U;
        return (int)((line.parity == 1 ? !ones : ones) != f->bad_parity);
    }
    return k == line.bits + 1 + (line.parity != 0) ? !f->bad_stop : 1;
}

static int level_at(double clock) {
    if (!line.n) return 1;  // before the first set_line: idle
    unsigned total = 0, frame_bits = line.bits + 2 + (line.parity != 0);
    for (unsigned i = 0; i < line.n; i++) total += frame_bits + line.f[i].gap;
    unsigned k = (unsigned)(uint64_t)(fmod(clock, total * line.bit) / line.bit);
    for (unsigned i = 0; i < line.n; i++) {
        unsigned len = frame_bits + line.f[i].gap;
        if (k < len) return bit_of(&line.f[i], k);
        k -= len;
    }
    return 1;
}

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    int v = level_at((double)clock) != line.low ? 60 : -60;
    s->a_rise = s->a_fall = (uint8_t)(int8_t)v;
    s->b_rise = s->b_fall = (uint8_t)(int8_t)(scope_two() ? -v : v);  // CH2, or CH1's second half
}

// ---- helpers ----

static char reply[512];
static int scpi_err(const char *cmd) {
    static char in[SCPI_LINE_MAX + 1];
    scpi_out_t out = {.buf = reply, .cap = sizeof reply - 1};
    strcpy(in, cmd);
    bool any = scpi_execute(in, strlen(in), &out);
    reply[any ? out.len : 0] = 0;
    reply[strcspn(reply, "\n")] = 0;
    sertrig_poll();  // the main loop's
    return scpi_error_pop();
}
static void scpi(const char *cmd) {
    int e = scpi_err(cmd);
    CHECK(e == 0, "%s: error %d", cmd, e);
}
static const char *ask(const char *cmd) { return scpi_err(cmd), reply; }
#define ASK(cmd, want) CHECK(!strcmp(ask(cmd), want), "%s gave '%s'", cmd, reply)

static void set_line(const struct frame *f, unsigned n, double baud, unsigned bits, unsigned parity, bool low) {
    line = (struct line){f, n, bits, parity, 125e6 / baud, low};
}

static void boot(void) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}
    scope_init();
    gw_adc_source(adc, NULL);
    scope_settled();
    scpi_init("SER", "1");
    static uint32_t inject;
    zoyi_scpi_register("0", &inject);
    osc_scpi_register();  // the decoder's too
    sertrig_scpi_register();
    scope_set_range_ch(1, 4);
    scope_set_probe(1, 1);
    scope_set_trigger_uv(0);
    scope_set_timebase(timebase_find(5e-6));
}

static bool single(uint32_t us) {
    scope_set_sweep(SCOPE_SWEEP_SINGLE);  // stopped, TRIG:SWE SING would only choose it
    struct scope_info si;
    uint64_t end = gw_time_ns() + (uint64_t)us * 1000U;
    do scope_poll(), sertrig_poll(), scope_info(&si);
    while (si.running && gw_time_ns() < end);
    CHECK(!(fpga_read(0x1A) & 0x20), "the start was refused");
    return !si.running;
}

// The decoded frame the last record's trigger lies in, its number in the record too; NULL: none
static const struct dec_item *at_trigger(unsigned *index) {
    const struct dec_item *it;
    struct decode_status ds;
    decode_capture();
    decode_status(&ds);
    unsigned n = decode_items(&it);
    for (unsigned i = 0; i < n; i++) {
        if (it[i].start > ds.trig || it[i].end < ds.trig) continue;
        if (index) *index = i;
        return &it[i];
    }
    printf("  no frame at %ld of %u, state %d\n", (long)ds.trig, n, ds.state);
    return NULL;
}

// How far from the middle of its bit, the start bit for Start, else the stop bit, the trigger is, in clocks of 8 ns
static double clocks_off(const struct dec_item *it) {
    struct decode_status ds;
    struct scope_serial s;
    decode_status(&ds);
    scope_serial(&s);
    double half = line.bit * ds.rate_hz / 125e6 / 2, mid = s.event == SCOPE_SE_START ? it->start + half : it->end + 1 - half;
    return fabs(ds.trig - mid) * 125e6 / ds.rate_hz;
}

// A few Singles, each on a frame of value V (-1: any) whose errors are FLAGS
static void lands_on(int v, unsigned flags) {
    for (unsigned k = 0; k < 2; k++) {
        CHECK(single(100000), "no trigger");
        const struct dec_item *it = at_trigger(NULL);
        CHECK(it && (v < 0 || it->value == (unsigned)v) && (it->flags & (DEC_F_FRAMING | DEC_F_PARITY)) == flags,
              "value %02X flags %X, not %02X %X", it ? (unsigned)it->value : 0, it ? it->flags : 0, (unsigned)v, flags);
        if (it) CHECK(clocks_off(it) <= 2, "%.1f clocks off the bit's middle", clocks_off(it));
        gw_run_clocks(777);
    }
}

static const struct frame text[] = {{0x55, 0, 0, 2}, {0x41, 0, 0, 0}, {0xCC, 0, 0, 0}, {0x0D, 0, 0, 40},
                                    {0x7E, 0, 0, 0}, {0x42, 0, 0, 3}, {0xF0, 0, 0, 60}};
#define COUNT(a) (sizeof(a) / sizeof(a)[0])

static void data(void) {
    boot();
    set_line(text, COUNT(text), 1e6, 8, 0, false);
    CHECK(scope_can_serial());
    ASK("TRIG:UART:TYPE?;:TRIG:UART:QUAL?;:TRIG:UART:IDLE?", "RDAT;EQU;1.0000000e-03");
    ASK("TRIG:UART:STAT?", "NOBAUD,0");
    scpi("DEC:PROT UART");
    scpi("DEC:UART:BAUD 1000000");
    ASK("TRIG:UART:STAT?", "OK,1000000");
    scpi("TRIG:UART:DATA #H41");
    scpi("TRIG:MODE UART");
    ASK("TRIG:MODE?", "UART");
    CHECK(fpga_read(0x30) == 0x70 && fpga_read(0x3F) == 0x1B41 && fpga_read(0x37) == 32000 && fpga_read(0x38) == 0 && last_reg == 0x3F,
          "MODE %04X SERIAL %04X T2 %u last %02X", fpga_read(0x30), fpga_read(0x3F), fpga_read(0x37), last_reg);
    lands_on(0x41, 0);
    scpi("TRIG:UART:DATA \"CR\"");
    lands_on(0x0D, 0);
    scpi("TRIG:UART:DATA 239;:TRIG:UART:QUAL GRE");
    lands_on(0xF0, 0);
    scpi("TRIG:UART:DATA 14;:TRIG:UART:QUAL LESS");
    lands_on(0x0D, 0);
    scpi("TRIG:UART:DATA #H99;:TRIG:UART:QUAL EQU");
    CHECK(!single(3000), "a value that never comes triggered");
    scpi("TRIG:UART:QUAL NOT");
    lands_on(-1, 0);
    scpi("TRIG:UART:TYPE RSTA");
    lands_on(-1, 0);
    scpi("TRIG:UART:TYPE RSTO");
    lands_on(-1, 0);
    // The Nth frame after a silence: 40 us before 7E, 60 us before 55
    static const struct { const char *burst; int v; } burst[] = {{"1", 0x7E}, {"2", 0x42}, {"3", 0xF0}};
    scpi("TRIG:UART:TYPE RSTO;:TRIG:UART:IDLE 30us");
    scpi("TRIG:UART:TYPE RDAT;:TRIG:UART:QUAL GRE;:TRIG:UART:DATA 0");
    for (unsigned i = 0; i < COUNT(burst); i++) {
        char cmd[48] = "TRIG:UART:BURS ";
        scpi(strcat(cmd, burst[i].burst));
        CHECK(single(100000));
        const struct dec_item *it = at_trigger(NULL);
        static const uint8_t other[] = {0x55, 0x41, 0xCC};  // the same place after the other silence
        CHECK(it && (it->value == (unsigned)burst[i].v || it->value == other[i]), "burst %u: %02X", i + 1, it ? (unsigned)it->value : 0);
    }
    scpi("TRIG:UART:IDLE 50us;:TRIG:UART:BURS 4");  // only the longer silence
    CHECK(fpga_read(0x35) == 6250 && fpga_read(0x3B) == 4);
    lands_on(0x0D, 0);
    scpi("TRIG:UART:IDLE 10;:TRIG:SWE AUTO");
    CHECK((fpga_read(0x35) | (uint32_t)fpga_read(0x36) << 16) == 1250000000U);
    double wait = (fpga_read(0x16) | (uint32_t)fpga_read(0x17) << 16) * (1e6 / gw_ms_ns()) / 125e6;  // the quick model's is shorter
    CHECK(wait > 10 && wait < 10.2, "Auto waits %g s", wait);
    gw_close();
}

static const struct frame faults[] = {{0x31, 0, 0, 3}, {0x32, 1, 0, 0}, {0x33, 0, 0, 20}, {0x34, 0, 1, 4}, {0x35, 0, 0, 30}};

static void errors(void) {
    boot();
    set_line(faults, COUNT(faults), 1e6, 8, 2, false);
    scpi("DEC:PROT UART;:DEC:UART:BAUD 1000000;:DEC:UART:PAR EVEN");
    scpi("TRIG:MODE UART;:TRIG:UART:TYPE PAR");
    CHECK(fpga_read(0x3F) == 0x3C00, "SERIAL %04X", fpga_read(0x3F));
    lands_on(0x32, DEC_F_PARITY);
    scpi("TRIG:UART:TYPE FRAM");
    lands_on(0x34, DEC_F_FRAMING);
    scpi("DEC:UART:PAR NONE;:TRIG:UART:TYPE PAR");
    ASK("TRIG:UART:STAT?", "NOPARITY,1000000");
    // RS-232 idles low whatever DEC:UART:POL says; 7 bits, odd
    set_line(text, 4, 1e6, 7, 1, true);
    scpi("DEC:PROT RS232;:DEC:UART:BITS 7;:DEC:UART:PAR ODD;:TRIG:UART:TYPE RDAT;:TRIG:UART:DATA \"A\"");
    scpi("TRIG:EDGE:SLOP POS");
    CHECK((fpga_read(0x30) & 0x7F) == 0x71 && fpga_read(0x3F) == 0x7341, "MODE %04X SERIAL %04X", fpga_read(0x30), fpga_read(0x3F));
    lands_on(0x41, 0);
    ASK("TRIG:EDGE:SLOP?", "POS");
    // CH2, which has the inverse: an ordinary line there
    scpi("CHAN2:DISP ON;:CHAN2:OFFS 0;:DEC:PROT UART;:DEC:UART:SOUR CHAN2;:TRIG:EDGE:SOUR CHAN2");
    scope_set_range_ch(2, 4);
    scope_set_probe(2, 1);
    scope_set_trigger_uv(0);
    CHECK((fpga_read(0x30) & 0x7F) == 0x74);
    lands_on(0x41, 0);
    // RS-485 on CH1 - CH2: CH2 is the inverse of the line it reads
    scpi("DEC:PROT RS485");
    CHECK((fpga_read(0x30) & 0x7F) == 0x75);
    scpi("TRIG:EDGE:SOUR CHAN1");
    CHECK((fpga_read(0x30) & 0x7F) == 0x70);
    gw_close();
}

// Auto: the start bit's edge until a decode has found the rate; AC coupling set
// aside; then another kind as if nothing had been
static void automatic(void) {
    boot();
    set_line(text, COUNT(text), 1e6, 8, 0, false);
    scpi("TRIG:EDGE:SLOP POS;:TRIG:COUP AC");
    scpi("DEC:PROT UART;:DEC:UART:BAUD AUTO;:TRIG:UART:DATA 126;:TRIG:MODE UART");
    ASK("TRIG:UART:STAT?", "NOBAUD,0");
    CHECK(fpga_read(0x30) == 1 && setups == 0, "MODE %04X, %u setups", fpga_read(0x30), setups);  // Edge, falling, DC
    CHECK(single(100000) && decode_capture() > 0);
    sertrig_poll();
    ASK("TRIG:UART:STAT?", "OK,1000000");
    CHECK(fpga_read(0x30) == 0x70 && fpga_read(0x3F) == 0x1B7E, "MODE %04X SERIAL %04X", fpga_read(0x30), fpga_read(0x3F));
    lands_on(0x7E, 0);
    scpi("TRIG:HOLD 1us;:TRIG:EDGE:LEV 0.05;:TIM:SCAL 1e-5;:TRIG:HOLD 0");
    scpi("TRIG:UART:IDLE 2us;:TRIG:UART:BASE ASC;:TRIG:EDGE:SLOP NEG");
    CHECK(fpga_read(0x30) == 0x70 && fpga_read(0x3F) == 0x1B7E);
    // A byte whose shortest pulse is two bits long doesn't move the rate
    static const struct frame same[] = {{0xCC, 0, 0, 20}, {0xCC, 0, 0, 40}};
    set_line(same, 2, 1e6, 8, 0, false);
    scpi("TRIG:UART:DATA #HCC");
    CHECK(single(100000) && decode_capture() > 0);
    ASK("TRIG:UART:STAT?", "OK,1000000");
    // but a line at another rate does
    set_line(text, COUNT(text), 5e5, 8, 0, false);
    scpi("TRIG:SWE AUTO;:RUN");
    struct scope_info si;
    for (uint64_t end = gw_time_ns() + 60000000U; gw_time_ns() < end;) gw_run_clocks(500), scope_poll();
    scpi("STOP");
    for (int k = 0; k < 3000; k++) scope_poll();
    scope_info(&si);
    CHECK(!si.running && decode_capture() > 0);
    ASK("TRIG:UART:STAT?", "OK,500000");
    CHECK(fpga_read(0x37) == 64000);
    // In Normal an old rate finds no trigger, so no record to find the new one in: it waits, also while the decoder
    // reads the old record (a restart, which read as triggered), and Force brings a record
    scpi("TIM:SCAL 2e-5;:TRIG:UART:DATA 126;:TRIG:SWE NORM;:RUN");
    for (uint64_t end = gw_time_ns() + 5000000U; gw_time_ns() < end;) gw_run_clocks(500), scope_poll();
    ASK("TRIG:STAT?", "TD");
    set_line(text, COUNT(text), 2.5e5, 8, 0, false);
    scpi("TRIG:UART:DATA 90");
    // The reads come before one capture has waited its 100 ms (the screen's at 50 ms/div): the waits add up
    for (int k = 0; k < 4; k++) {
        for (uint32_t from = gw_millis(); gw_millis() - from < 60;) gw_run_clocks(500), scope_poll();
        decode_capture();
    }
    ASK("TRIG:STAT?", "WAIT");
    decode_capture();
    for (int k = 0; k < 40; k++) {
        gw_run_clocks(2000), scope_poll();
        ASK("TRIG:STAT?", "WAIT");
    }
    ASK("TRIG:UART:STAT?", "OK,500000");
    scpi("TRIG:FORC");
    for (uint64_t end = gw_time_ns() + 5000000U; gw_time_ns() < end;) gw_run_clocks(500), scope_poll();
    CHECK(decode_capture() > 0);
    sertrig_poll();
    ASK("TRIG:UART:STAT?", "OK,250000");
    // Auto chosen again forgets it
    scpi("DEC:UART:BAUD AUTO");
    ASK("TRIG:UART:STAT?", "NOBAUD,0");
    // A line that gets faster, its frames apart: each reads without an error at the rate before too
    static const struct frame apart[] = {{0x55, 0, 0, 60}, {0x41, 0, 0, 60}, {0x7E, 0, 0, 60}, {0x0D, 0, 0, 60}, {0xF0, 0, 0, 60}};
    static const char *const rates[] = {"OK,250000", "OK,500000", "OK,1000000"};
    scpi("TRIG:SWE AUTO");
    for (unsigned k = 0; k < COUNT(rates); k++) {
        set_line(apart, COUNT(apart), 2.5e5 * (1U << k), 8, 0, false);
        for (uint64_t end = gw_time_ns() + 120000000U; gw_time_ns() < end;) gw_run_clocks(500), scope_poll();  // Auto's wait
        CHECK(decode_capture() > 0);
        sertrig_poll();
        ASK("TRIG:UART:STAT?", rates[k]);
    }
    scpi("TIM:SCAL 1e-5;:STOP");
    // Another kind, and back: the coupling and the edge as they were
    set_line(text, COUNT(text), 1e6, 8, 0, false);
    scpi("DEC:UART:BAUD 1000000;:TRIG:MODE PULS;:TRIG:WHEN GRE;:TRIG:TIME:LOW 4.5us;:TRIG:COUP DC;:TRIG:EDGE:LEV 0;:TRIG:EDGE:SLOP NEG");
    CHECK((fpga_read(0x30) & 0x71) == 0x11);
    CHECK(single(100000), "a pulse");  // F0's low, 5 bits
    scpi("TRIG:COUP AC");
    unsigned was = setups;
    scpi("TRIG:MODE EDGE");
    ASK("TRIG:COUP?", "AC");
    CHECK(fpga_read(0x30) >> 8 != 0 && setups == was);
    scpi("TRIG:MODE UART;:TRIG:UART:DATA 126");
    CHECK(fpga_read(0x30) == 0x70);
    lands_on(0x7E, 0);
    // A rate past the hardware's
    struct scope_serial_line fast = {20000000, 8, 0, false};
    scope_set_serial_line(&fast);
    CHECK(scope_serial_state(NULL) == SCOPE_SER_FAST && fpga_read(0x30) == 1);
    gw_close();
}

// Interleaved, one channel at a fine timebase: the frame there too
static void interleaved(void) {
    boot();
    set_line(text, COUNT(text), 5e6, 8, 0, false);
    scpi("DEC:PROT UART;:DEC:UART:BAUD 5000000;:TRIG:UART:DATA #B01000010;:TRIG:MODE UART;:TIM:SCAL 5e-7");
    lands_on(0x42, 0);
    gw_close();
}

static void refused(void) {
    older = true;
    boot();
    CHECK(!scope_can_serial() && scope_can_trig_kinds());
    CHECK(scpi_err("TRIG:MODE UART") == -241 && scpi_err("TRIG:UART:DATA 5") == -241);
    CHECK(scpi_err("TRIG:UART:STAT?") == -241);
    ASK("TRIG:MODE?", "EDGE");
    scpi("DEC:PROT UART;:DEC:UART:BAUD 1000000");
    set_line(text, COUNT(text), 1e6, 8, 0, false);
    CHECK(single(100000));
    older = false;
    gw_close();
}

// The commands' words, limits and errors
static void words(void) {
    boot();
    static const char *const same[][2] = {{"TYPE RSTArt", "RSTA"}, {"TYPE RSTOp", "RSTO"}, {"TYPE PARityerror", "PAR"},
        {"TYPE FRAMing", "FRAM"}, {"TYPE RDATa", "RDAT"}, {"QUAL NOTequal", "NOT"}, {"QUAL GREaterthan", "GRE"},
        {"QUAL LESSthan", "LESS"}, {"QUAL EQUal", "EQU"}, {"BASE ASCii", "ASC"}, {"BASE HEX", "HEX"}, {"DATA 255", "255"},
        {"DATA #HfF", "255"}, {"DATA #B101", "5"}, {"DATA \"A\"", "65"}, {"DATA 'a'", "97"}, {"DATA \"5\"", "53"},
        {"DATA \"nul\"", "0"}, {"DATA \"US\"", "31"}, {"DATA \"HT\"", "9"}, {"DATA \"SP\"", "32"}, {"DATA \"DEL\"", "127"},
        {"DATA \"DC4\"", "20"}, {"BURS 1", "1"}, {"BURS 4096", "4096"}, {"BURS OFF", "OFF"}, {"IDLE 10", "1.0000000e+01"},
        {"IDLE 1us", "1.0000000e-06"}, {"IDLE 9.999999", "9.9999990e+00"}};
    for (unsigned i = 0; i < COUNT(same); i++) {
        char cmd[64] = ":TRIGger:UART:";
        scpi(strcat(cmd, same[i][0]));
        strcpy(strchr(cmd, ' '), "?");
        CHECK(!strcmp(ask(cmd), same[i][1]), "%s: '%s'", same[i][0], reply);
    }
    static const struct { const char *cmd; int err; } bad[] = {{"TYPE TDATa", -224}, {"TYPE RD0", -224}, {"TYPE", -109},
        {"DATA 256", -222}, {"DATA -1", -222}, {"DATA #H100", -222}, {"DATA #HG", -104}, {"DATA #B2", -104}, {"DATA #H", -104},
        {"DATA A", -104}, {"DATA \"AB\"", -224}, {"DATA \"", -104}, {"DATA", -109}, {"BURS 0", -222}, {"BURS 4097", -222},
        {"BURS X", -104}, {"IDLE 0", -222}, {"IDLE 10.1", -222}, {"IDLE X", -104}, {"IDLE", -109}, {"QUAL BIG", -224}, {"BASE 3", -224}};
    for (unsigned i = 0; i < COUNT(bad); i++) {
        char cmd[64] = ":TRIGger:UART:";
        int e = scpi_err(strcat(cmd, bad[i].cmd));
        CHECK(e == bad[i].err, "%s: %d", bad[i].cmd, e);
    }
    CHECK(scpi_err(":SBUS1:UART:TRIG:DATA 5") == -113 && scpi_err("TRIG:MODE SBUS1") == -224);  // the name before 0.26.0
    ASK(":TRIG:UART:DATA?", "20");
    gw_close();
}

int main(int argc, char **argv) {
    static const struct { const char *name; void (*run)(void); } tests[] = {
        {"data", data}, {"errors", errors}, {"automatic", automatic}, {"interleaved", interleaved}, {"refused", refused}, {"words", words}};
    for (unsigned i = 0; i < COUNT(tests); i++) {
        for (int a = 1; a < argc || argc == 1; a++) {
            if (argc > 1 && strcmp(argv[a], tests[i].name)) continue;
            tests[i].run();
            decode_defaults();
            break;
        }
    }
    printf("gw_serial: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
