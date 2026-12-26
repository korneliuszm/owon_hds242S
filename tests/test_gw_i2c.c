// The I2C trigger (sertrig.c, scope.c, scope_hw_fh.c, decode_scpi.c, set over SCPI) on our gateware's Verilated core built
// with it: a bus into the ADC, SDA on CH1 and SCL on CH2 or the other way round, SCL not around 0 V; triggers on each
// event, the address, its direction, a byte and its comparisons, the one after it, its place and its acknowledge, each
// checked with the decoder's reading of the record, and the trigger's place there to the sample; values that never come;
// the levels, a channel switched off, hysteresis, segments, live pictures and other kinds afterwards; what is written and
// when; the commands' words and limits; and an image without it, which refuses.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "autoset.h"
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
#include "scope_keys.h"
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

static bool older;       // FEATURES reads without the I2C trigger, as today's released image
static unsigned starts;  // captures started
uint16_t fpga_read(uint8_t index) { return index == 0x0F && older ? gw_read(index) & 0x0FFFU : gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) {
    if (older) CHECK(!(index == 0x3F && value >> 15));
    if (index == 0x10 && value == 1) starts++;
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
int keyev_by_name(const char *n) { return (void)n, 0; }
bool uart_scpi_active(void) { return false; }
void dlog_app_register(void) {}
bool dlog_app_on(void) { return false; }
void mb_register(void) {}
enum trigout_err trigout_source_gen(void) { return TRIGOUT_NONE; }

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


// ---- the bus: transactions one after the other, round and round, in quarters of a bit ----

#define Q 80U  // clocks a quarter: 390 kHz
#define NACK 0x100
#define RD(a) ((a) << 1 | 1)
#define WR(a) ((a) << 1)
enum { S = -1, P = -2, IDLE = -3, END = -4 };
static const int talk[] = {S, WR(0x50), 0x10, S, RD(0x50), 0x12, 0x34, 0x56 | NACK, P, IDLE, IDLE,
                           S, WR(0x2A) | NACK, P, IDLE,
                           S, WR(0x50), 0x12, 0x40, 0x13, P, IDLE, IDLE, IDLE, END};
static uint8_t cells[4096];  // bit 0 SDA, bit 1 SCL
static unsigned ncells;
static bool swapped;         // SDA on CH2
#define MID 46  // SCL's middle, 50, as the front end's trim scales a sample at 200 mV/div
#define NEAR(reg, n) (abs((int16_t)fpga_read(reg) - (n)) <= 1)
static int sda_at[2] = {60, -60}, scl_at[2] = {90, 10};  // counts, high and low
static bool quiet;           // both lines rest high

static void cell(unsigned sda, unsigned scl) { cells[ncells++] = (uint8_t)(sda | scl << 1); }
static void bit(unsigned v) { cell(v, 0), cell(v, 1), cell(v, 1), cell(v, 0); }
static void set_bus(const int *t) {
    ncells = 0;
    bool open = false;
    for (; *t != END; t++) {
        if (*t == S) {
            if (open) cell(1, 0), cell(1, 1);
            cell(1, 1), cell(0, 1), cell(0, 0);
            open = true;
        } else if (*t == P) {
            cell(0, 0), cell(0, 1), cell(1, 1);
            open = false;
        } else if (*t == IDLE) {
            for (int i = 0; i < 40; i++) cell(1, 1);
        } else {
            for (int b = 7; b >= 0; b--) bit((unsigned)*t >> b & 1U);
            bit(*t & NACK ? 1 : 0);
        }
    }
}

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    unsigned c = quiet || !ncells ? 3U : cells[clock / Q % ncells];
    int sda = sda_at[!(c & 1U)], scl = scl_at[!(c & 2U)];
    int a = swapped ? scl : sda, b = swapped ? sda : scl;
    s->a_rise = s->a_fall = (uint8_t)(int8_t)a;
    s->b_rise = s->b_fall = (uint8_t)(int8_t)(scope_two() ? b : a);
}

static void run_ms(double ms) {
    for (uint64_t end = gw_time_ns() + (uint64_t)(ms * gw_ms_ns()); gw_time_ns() < end;) gw_run_clocks(500), scope_poll(), sertrig_poll();
}

// Until a picture with both lines moving has been measured: its swings are what the levels are set by
static void drawn(void) {
    struct scope_meas a, b;
    int k = 0;
    scpi("TRIG:SWE AUTO;:RUN");
    run_ms(130);  // past Auto's own trigger, so nothing of the picture before is left
    do run_ms(20), scope_measure(1, &a), scope_measure(2, &b);
    while ((a.swing < 30 || b.swing < 30) && ++k < 20);
    CHECK(k < 20, "swings %u %u", a.swing, b.swing);
}

static void boot(void) {
    older = false;
    swapped = quiet = false;
    set_bus(talk);
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}
    scope_init();
    gw_adc_source(adc, NULL);
    scope_settled();
    scpi_init("SER", "1");
    static uint32_t inject;
    zoyi_scpi_register("0", &inject);
    osc_scpi_register();
    sertrig_scpi_register();
    CHECK(scope_set_display(2, true));
    for (int ch = 1; ch <= 2; ch++) {
        scope_set_range_ch(ch, 4);
        scope_set_probe(ch, 1);
        scope_set_pos(ch, 0);
    }
    scope_set_trigger_uv(0);
    scope_set_timebase(timebase_find(5e-6));
    scpi("DEC:PROT I2C;:DEC:I2C:SDA CHAN1");
    drawn();
}

static bool single(uint32_t us) {
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    struct scope_info si;
    uint64_t end = gw_time_ns() + (uint64_t)us * 1000U;
    do scope_poll(), sertrig_poll(), scope_info(&si);
    while (si.running && gw_time_ns() < end);
    CHECK(!(fpga_read(0x1A) & 0x20), "the start was refused");
    return !si.running;
}

// The decoder's item whose acknowledge the trigger is at, to the sample: SCL rises half a bit before the item's end
// (i2c.c: the sample before SCL's fall). NULL: none
static const struct dec_item *at_trigger(int *before) {
    const struct dec_item *it;
    struct decode_status ds;
    decode_capture();
    decode_status(&ds);
    unsigned n = decode_items(&it);
    for (unsigned i = 0; i < n; i++) {
        if (it[i].start > ds.trig || it[i].end < ds.trig) continue;
        int off = ds.trig - (it[i].end + 1 - (int)(2 * Q * (ds.rate_hz / 125e6)));
        CHECK(off >= -1 && off <= 1, "the trigger %d samples off SCL's rise", off);
        *before = i && !(it[i].flags & DEC_F_START) ? (int)it[i - 1].value : -1;
        return &it[i];
    }
    printf("  no byte at %ld of %u, state %d\n", (long)ds.trig, n, ds.state);
    return NULL;
}

// Singles, each on a byte of value V after BEFORE (-1: any, or none), its acknowledge as ACK (1, 0; -1: any)
static void lands_on(const char *what, int v, int before, int ack) {
    for (unsigned k = 0; k < 2; k++) {
        CHECK(single(4000), "%s: no trigger", what);
        int prev = -1;
        const struct dec_item *it = at_trigger(&prev);
        CHECK(it && (v < 0 || it->value == (unsigned)v) && (before < 0 || prev == before) &&
              (ack < 0 || !!(it->flags & DEC_F_ACK) == ack),
              "%s: %02X after %02X flags %X", what, it ? (unsigned)it->value : 0, (unsigned)prev, it ? it->flags : 0);
        gw_run_clocks(7770);
    }
}

// The same for START and STOP: the trigger D quarters before an item's first SCL rise, or after its last bit's fall
static void edge_lands(const char *what, bool stop, int want) {
    for (unsigned k = 0; k < 2; k++) {
        CHECK(single(4000), "%s: no trigger", what);
        const struct dec_item *it;
        struct decode_status ds;
        decode_capture();
        decode_status(&ds);
        unsigned n = decode_items(&it), found = 0;
        for (unsigned i = 0; i < n; i++) {
            if (!(it[i].flags & (stop ? DEC_F_STOP : DEC_F_START)) || (want >= 0 && it[i].value != (unsigned)want)) continue;
            int at = stop ? it[i].end + 1 + 3 * (int)Q : it[i].start - 3 * (int)Q;
            if (ds.trig - at >= -1 && ds.trig - at <= 1) found++;
        }
        CHECK(found == 1, "%s: not at one, %ld of %u items", what, (long)ds.trig, n);
        gw_run_clocks(7770);
    }
}

#define COUNT(a) (sizeof(a) / sizeof(a)[0])
#define T "TRIG:I2C:"
#define FRESH T "PATT:ADDR -1;:" T "DIR EITH;:" T "PATT:DATA -1;:" T "PATT:DAT2 -1;:" T "QUAL EQU;:" T "BYTE ANY;:" T "ACKN ANY"
static uint32_t reg32(uint8_t lo) { return fpga_read(lo) | (uint32_t)fpga_read((uint8_t)(lo + 1)) << 16; }

static void events(void) {
    boot();
    CHECK(scope_can_i2c() && scope_can_serial());
    ASK("TRIG:MODE?;:" T "TYPE?;:" T "PATT:ADDR?;:" T "STAT?", "EDGE;STAR;-1;OK,CHAN1");
    scpi("TRIG:MODE I2C");
    ASK("TRIG:MODE?", "I2C");
    CHECK(fpga_read(0x30) == 0x70 && fpga_read(0x3F) == 0x9900 && reg32(0x35) == 0 && reg32(0x37) == 0 && fpga_read(0x3B) == 0 &&
          fpga_read(0x34) == 0, "MODE %04X SERIAL %04X", fpga_read(0x30), fpga_read(0x3F));
    // SDA's middle is 0
    CHECK(NEAR(0x31, 0) && NEAR(0x33, MID), "levels %d %d", (int16_t)fpga_read(0x31), (int16_t)fpga_read(0x33));
    edge_lands("START", false, -1);
    scpi(T "TYPE STOP");
    edge_lands("STOP", true, -1);
    scpi(T "TYPE REST");
    edge_lands("repeated START", false, RD(0x50));
    scpi(T "TYPE ADDR");
    lands_on("any address", -1, -1, -1);
    scpi(T "PATT:ADDR #H50;:" T "DIR READ");
    CHECK(fpga_read(0x3F) == 0x9C00 && reg32(0x37) == 0xFFA1, "SERIAL %04X T2 %08lX", fpga_read(0x3F), (unsigned long)reg32(0x37));
    lands_on("50 read", RD(0x50), -1, 1);
    scpi(T "DIR WRIT");
    lands_on("50 write", WR(0x50), -1, 1);
    scpi(T "PATT:ADDR -1;:" T "DIR READ");
    lands_on("any read", RD(0x50), -1, 1);
    scpi(T "DIR EITH;:" T "PATT:ADDR #H2A");
    lands_on("2A", WR(0x2A), -1, 0);
    scpi(T "PATT:ADDR -1;:" T "ACKN NACK");
    lands_on("address not acknowledged", WR(0x2A), -1, 0);
    scpi(T "ACKN ANY;:" T "TYPE NACK");
    lands_on("not acknowledged", -1, -1, 0);
    scpi(T "PATT:ADDR #H50");
    lands_on("not acknowledged by 50", 0x56, 0x34, 0);
    scpi(T "PATT:ADDR #H51");
    CHECK(!single(3000), "51 never comes");
    scpi(T "TYPE ADDR");
    CHECK(!single(3000), "51 never comes as an address");
    gw_close();
}

static void patterns(void) {
    boot();
    scpi("TRIG:MODE I2C;:" T "TYPE DATA");
    static const struct { const char *set; int v, before, ack; } rows[] = {  // v -2: never
        {"PATT:DATA #H34", 0x34, 0x12, 1},
        {"PATT:DATA #H12;:" T "PATT:ADDR #H50;:" T "DIR WRIT", 0x12, WR(0x50), 1},
        {"PATT:DATA #H12;:" T "DIR READ", 0x12, RD(0x50), 1},
        {"PATT:DATA #H12;:" T "PATT:ADDR #H2A", -2, 0, 0},
        {"PATT:DATA #H40;:" T "QUAL GRE", 0x56, 0x34, 0},
        {"PATT:DATA #H12;:" T "QUAL LESS", 0x10, WR(0x50), 1},
        {"PATT:DATA #H12;:" T "QUAL NOT;:" T "BYTE 1", 0x10, WR(0x50), 1},
        {"PATT:DATA #H00;:" T "QUAL LESS", -2, 0, 0},
        {"PATT:DATA -1;:" T "QUAL GRE;:" T "DIR READ;:" T "BYTE 2", 0x34, 0x12, 1},  // any byte: no comparison
        {"BYTE 3;:" T "DIR READ", 0x56, 0x34, 0},
        {"BYTE 3;:" T "DIR READ;:" T "ACKN ACK", -2, 0, 0},
        {"BYTE 4", -2, 0, 0},
        {"ACKN NACK", 0x56, 0x34, 0},
        {"PATT:DATA #H12;:" T "PATT:DAT2 #H40", 0x40, 0x12, 1},
        {"PATT:DATA #H12;:" T "PATT:DAT2 #H40;:" T "QUAL LESS", 0x34, 0x12, 1},
        {"PATT:DATA #H12;:" T "PATT:DAT2 #H34;:" T "BYTE 1", 0x34, 0x12, 1},
        {"PATT:DATA #H12;:" T "PATT:DAT2 #H34;:" T "BYTE 2", -2, 0, 0},
        {"PATT:DATA -1;:" T "PATT:DAT2 #H13", 0x13, 0x40, 1},
        {"PATT:DATA #H3F;:" T "PATT:DATA:MASK #HF0", 0x34, 0x12, 1},
        {"PATT:ADDR #H2F;:" T "PATT:ADDR:MASK #H50;:" T "PATT:DATA #H12", -2, 0, 0},  // 0xxxx: no such address
        {"PATT:ADDR #H5F;:" T "PATT:ADDR:MASK #H70;:" T "PATT:DATA #H13", 0x13, 0x40, 1},
    };
    for (unsigned i = 0; i < COUNT(rows); i++) {
        char cmd[200] = T;
        scpi(FRESH);
        scpi(strcat(cmd, rows[i].set));
        if (rows[i].v == -2) CHECK(!single(3000), "%s never comes", rows[i].set);
        else lands_on(rows[i].set, rows[i].v, rows[i].before, rows[i].ack);
    }
    // The registers of a second byte with a place and an address
    scpi(FRESH);
    scpi(T "PATT:ADDR #H2A;:" T "DIR WRIT;:" T "PATT:DATA #H1F;:" T "PATT:DATA:MASK #HF");
    scpi(T "PATT:DAT2 #H81;:" T "QUAL GRE;:" T "BYTE 7;:" T "ACKN ACK");
    CHECK(fpga_read(0x3F) == 0xBD81 && reg32(0x37) == 0xFFFF54 && reg32(0x35) == 0x0F0F && fpga_read(0x3B) == 8 && fpga_read(0x34) == 2,
          "%04X %08lX %08lX", fpga_read(0x3F), (unsigned long)reg32(0x37), (unsigned long)reg32(0x35));
    // Auto waits for the slowest bus's bytes first
    scpi(FRESH);
    scpi(T "BYTE 1000;:TRIG:SWE AUTO");
    double wait = reg32(0x16) * (1e6 / gw_ms_ns()) / 125e6;
    CHECK(wait > 1.0 && wait < 1.01, "Auto waits %g s", wait);
    gw_close();
}

// The channels: SDA on the decoder's, the levels each line's own, one switched off, the other kinds afterwards
static void lines(void) {
    boot();
    CHECK(scpi_err("CHAN2:DISP OFF") == 0);
    ASK(T "STAT?", "ONECHAN,CHAN1");
    CHECK(scpi_err("TRIG:MODE I2C") == -221);
    ASK("TRIG:MODE?", "EDGE");
    scpi("CHAN2:DISP ON;:DEC:PROT UART;:DEC:I2C:SDA CHAN2");  // whatever is decoded
    swapped = true;
    drawn();
    scpi("TRIG:EDGE:SLOP POS;:TRIG:COUP AC;:TRIG:MODE I2C");
    CHECK(fpga_read(0x30) == 0x74 && NEAR(0x31, 0) && NEAR(0x33, MID), "MODE %04X, levels %d %d", fpga_read(0x30),
          (int16_t)fpga_read(0x31), (int16_t)fpga_read(0x33));
    ASK(T "STAT?;:DEC:PROT?", "OK,CHAN2;UART");
    scpi("DEC:PROT I2C;:" T "TYPE DATA;:" T "PATT:DATA #H34");
    ASK("DEC:I2C:SDA?", "CHAN2");
    lands_on("SDA on CH2", 0x34, 0x12, 1);
    // A level of either channel, by its own V/div: the trigger's source says whose
    scpi("TRIG:EDGE:SOUR CHAN1;:TRIG:EDGE:LEV 0.384");  // 200 mV/div: 48 counts
    CHECK(fpga_read(0x33) == 48 && NEAR(0x31, 0) && fpga_read(0x30) == 0x74, "SCL's %d", (int16_t)fpga_read(0x33));
    scpi("TRIG:EDGE:SOUR CHAN2;:TRIG:EDGE:LEV 0.08");
    CHECK(fpga_read(0x31) == 10 && fpga_read(0x33) == 48, "SDA's %d", (int16_t)fpga_read(0x31));
    scpi("CHAN1:OFFS 0.08");  // the position moves the line's own level alone
    CHECK(fpga_read(0x31) == 10 && fpga_read(0x33) == 58, "%d %d", (int16_t)fpga_read(0x31), (int16_t)fpga_read(0x33));
    scpi("CHAN1:OFFS 0;:TRIG:EDGE:NREJ ON");
    CHECK(fpga_read(0x32) == 24, "hysteresis %u", fpga_read(0x32));
    lands_on("noise reject", 0x34, 0x12, 1);
    scl_at[0] = 124, scl_at[1] = 84;  // less room above it
    drawn();
    char toast[64];
    sk_level_50(toast, sizeof toast);
    CHECK(NEAR(0x33, 96) && NEAR(0x31, 0) && fpga_read(0x32) < 24 && fpga_read(0x32) >= 12, "%d %d, hysteresis %u",
          (int16_t)fpga_read(0x33), (int16_t)fpga_read(0x31), fpga_read(0x32));
    scl_at[0] = 90, scl_at[1] = 10;
    drawn();
    sk_level_50(toast, sizeof toast);
    scpi("TRIG:EDGE:NREJ OFF");
    // CH2 off while it is the type: CH1's falling edge, at its own level, and I2C again as CH2 comes back
    scpi("CHAN2:DISP OFF");
    ASK("TRIG:MODE?;:" T "STAT?", "I2C;ONECHAN,CHAN2");
    CHECK((fpga_read(0x30) & 0xFF7F) == 1, "MODE %04X", fpga_read(0x30));
    CHECK(single(4000), "one channel, no edge");
    scpi("CHAN2:DISP ON");
    CHECK(fpga_read(0x30) == 0x74 && (fpga_read(0x3F) & 0xFFU) == 0x34);
    drawn();
    sk_level_50(toast, sizeof toast);
    lands_on("CH2 on again", 0x34, 0x12, 1);
    // SDA's channel and the type in one command line: the new channel at once, before the main loop's next pass
    scpi("TRIG:MODE EDGE;:DEC:I2C:SDA CHAN1");
    char both[] = "DEC:I2C:SDA CHAN2;:TRIG:MODE I2C";
    scpi_out_t out = {.buf = reply, .cap = sizeof reply - 1};
    scpi_execute(both, strlen(both), &out);
    CHECK(fpga_read(0x30) == 0x74, "MODE %04X", fpga_read(0x30));
    // The decoder's source moved while it triggers: the trigger follows, and is written once
    swapped = false;
    scpi("TRIG:SWE NORM;:RUN;:DEC:I2C:SDA CHAN1");
    CHECK(fpga_read(0x30) == 0x70 && NEAR(0x31, MID) && NEAR(0x33, 0), "MODE %04X", fpga_read(0x30));
    sk_level_50(toast, sizeof toast);  // the lines changed places too
    drawn(), sk_level_50(toast, sizeof toast);
    unsigned was = starts;
    for (int k = 0; k < 50; k++) sertrig_poll();
    scpi(T "PATT:DATA #H34;:" T "TYPE DATA;:TRIG:MODE I2C;:DEC:I2C:SDA CHAN1");
    CHECK(starts == was, "%u starts for nothing", starts - was);
    lands_on("SDA on CH1 again", 0x34, 0x12, 1);
    // UART in its place, and back; Edge with its coupling and slope as they were
    scpi("DEC:UART:BAUD 100000;:TRIG:MODE UART");
    ASK("TRIG:MODE?", "UART");
    CHECK(fpga_read(0x3F) >> 15 == 0 && reg32(0x37) == 320000, "SERIAL %04X", fpga_read(0x3F));
    scpi("TRIG:MODE I2C");
    CHECK(fpga_read(0x3F) == 0x9D34 && reg32(0x37) == 0xFF0000);
    scpi("TRIG:MODE EDGE");
    ASK("TRIG:COUP?;:TRIG:EDGE:SLOP?", "AC;POS");
    CHECK((fpga_read(0x30) & 0x73) == 0 && fpga_read(0x30) >> 8);
    gw_close();
}

// Live pictures and segments: each capture's own place; holdoff; Force; Auto Setup sets both levels and ends in Edge
static void settings(void) {
    boot();
    scpi("TRIG:MODE I2C;:" T "TYPE DATA;:" T "PATT:DATA #H10;:TRIG:SWE NORM;:RUN");
    run_ms(80);
    ASK("TRIG:STAT?", "TD");
    scope_run(false);
    for (int k = 0; k < 3000; k++) scope_poll();
    int before;
    const struct dec_item *it = at_trigger(&before);
    CHECK(it && it->value == 0x10, "a stopped live record");
    // A change while stopped leaves the record its own place
    scpi("TRIG:MODE EDGE");
    it = at_trigger(&before);
    CHECK(it && it->value == 0x10, "the record moved with the trigger");
    scpi("TRIG:MODE I2C;:RUN");
    CHECK(scope_can_segments() && scope_set_segments_n(0));
    scope_set_segments(true);
    run_ms(80);
    scope_run(false);
    for (int k = 0; k < 3000; k++) scope_poll();
    struct scope_segs sg;
    scope_segs(&sg);
    CHECK(sg.held >= 2, "%u segments", sg.held);
    for (unsigned i = 1; i <= 4; i++) {  // 3 and 4: the same two, stepped to after another type was picked
        if (i == 3) scpi("TRIG:MODE EDGE");
        scope_segment_show(i > 2 ? i - 2 : i, false);
        it = at_trigger(&before);
        CHECK(it && it->value == 0x10, "segment %u", i);
    }
    scope_set_segments(false);
    scpi("TRIG:MODE I2C;:TRIG:HOLD 1ms");
    CHECK(reg32(0x39) == 125000);
    scpi("TRIG:HOLD 0;:" T "PATT:DATA #H99;:TRIG:SWE NORM;:RUN");
    run_ms(150);
    ASK("TRIG:STAT?", "WAIT");
    scpi("TRIG:FORC;:TRIG:SWE AUTO;:RUN");
    scope_level_dc_restore(1, 200000), scope_level_dc_restore(2, 0);
    char toast[64] = "";
    uint32_t from = board_millis();
    autoset_start(from);
    while (autoset_active() && board_millis() - from < 15000) {
        run_ms(5);
        if (autoset_poll(board_millis(), toast, sizeof toast)) break;
    }
    ASK("TRIG:MODE?", "EDGE");
    int d1 = (int16_t)fpga_read(0x31);
    CHECK(!autoset_active() && d1 >= -3 && d1 <= 3 && scope_level_dc_uv(2) == 0, "%s: levels %d, CH2's %ld uV", toast, d1, (long)scope_level_dc_uv(2));
    drawn();
    scpi("TRIG:MODE I2C");  // chosen again: both lines' middle
    CHECK((int)(scope_level_dc_uv(2) / 8000) > 30, "CH2's %ld uV", (long)scope_level_dc_uv(2));
    gw_close();
}

// An idle bus: Auto Setup finds no signal and gives the trigger back with both levels, cancelled too
static void idle(void) {
    boot();
    drawn();
    scpi("TRIG:MODE I2C");
    scope_set_trigger_uv(300000);  // SDA's middle here is near 0 V, where the level lost would not show
    char toast[64] = "";
    quiet = true;
    struct scope_meas m[2] = {{.swing = 99}};
    for (int k = 0; k < 30 && (m[0].swing > 3 || m[1].swing > 3); k++) run_ms(20), scope_measure(1, &m[0]), scope_measure(2, &m[1]);
    CHECK(m[0].swing <= 3 && m[1].swing <= 3, "swings %u %u", m[0].swing, m[1].swing);
    int64_t was[] = {scope_level_dc_uv(1), scope_level_dc_uv(2)};
    for (int cancel = 0; cancel < 2; cancel++) {
        uint32_t from = board_millis();
        autoset_start(from);
        for (uint32_t now = from; autoset_active() && now - from < 20000; now += 100) {  // its clock runs ahead: nothing changes on the lines
            run_ms(4);
            if (cancel && now - from > 300) autoset_cancel();
            if (autoset_poll(now, toast, sizeof toast)) break;
        }
        ASK("TRIG:MODE?", "I2C");
        CHECK(cancel || strstr(toast, "no signal"), "%s", toast);
        for (int ch = 1; ch <= 2; ch++) {
            int64_t d = scope_level_dc_uv(ch) - was[ch - 1];
            CHECK(d > -100000 && d < 100000, "%d: CH%d's level %ld uV, was %ld", cancel, ch, (long)scope_level_dc_uv(ch), (long)was[ch - 1]);
        }
    }
    gw_close();
}

static void refused(void) {
    boot();
    gw_close();
    older = true;
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}
    scope_init();
    gw_adc_source(adc, NULL);
    CHECK(!scope_can_i2c() && scope_can_serial());
    static const char *const no[] = {"TRIG:MODE I2C", T "TYPE ADDR", T "PATT:ADDR 5", T "PATT:DATA:MASK 5", T "BYTE 5", T "STAT?"};
    for (unsigned i = 0; i < COUNT(no); i++) {
        int e = scpi_err(no[i]);
        CHECK(e == -241, "%s: %d", no[i], e);
    }
    scpi("DEC:UART:BAUD 1000000;:TRIG:MODE UART");
    ASK("TRIG:MODE?;:" T "TYPE?", "UART;STAR");
    CHECK(fpga_read(0x30) == 0x70 && !scope_pick_i2c() && !scope_set_trig_kind(SCOPE_TK_I2C));
    older = false;
    gw_close();
}

static void words(void) {
    boot();
    static const char *const same[][2] = {{"TYPE STOP", "STOP"}, {"TYPE RESTart", "REST"}, {"TYPE ADDRess", "ADDR"},
        {"TYPE NACKnowledge", "NACK"}, {"TYPE DATA", "DATA"}, {"TYPE STARt", "STAR"}, {"DIR READ", "READ"}, {"DIR WRITe", "WRIT"},
        {"DIR EITHer", "EITH"}, {"ACKN NACK", "NACK"}, {"ACKN ACK", "ACK"}, {"ACKN ANY", "ANY"}, {"QUAL NOTequal", "NOT"},
        {"QUAL GREaterthan", "GRE"}, {"QUAL LESSthan", "LESS"}, {"QUAL EQUal", "EQU"}, {"BYTE 1", "1"}, {"BYTE 4096", "4096"},
        {"BYTE ANY", "ANY"}, {"PATT:ADDR 127", "127"}, {"PATT:ADDR 0x50", "80"}, {"PATT:ADDR \"0x2a\"", "42"},
        {"PATT:ADDR:MASK #H70", "112"}, {"PATT:ADDR #B101", "5"}, {"PATT:ADDR -1", "-1"}, {"PATT:DATA 255", "255"},
        {"PATT:DATA 0xFFFFFFFF", "-1"}, {"PATT:DATA #H0", "0"}, {"PATT:DATa2 #HfF", "255"}, {"PATT:DAT2:MASK 0", "0"},
        {"PATT:DATA2 -1", "-1"}};
    for (unsigned i = 0; i < COUNT(same); i++) {
        char cmd[80] = ":TRIGger:I2C:", *p;
        scpi(strcat(cmd, same[i][0]));
        if ((p = strchr(cmd, ' '))) strcpy(p, "?");
        CHECK(!strcmp(ask(cmd), same[i][1]), "%s: '%s'", same[i][0], reply);
    }
    static const struct { const char *cmd; int err; } bad[] = {{"TYPE READ7", -224}, {"TYPE ANACk", -224}, {"TYPE", -109},
        {"DIR", -109}, {"DIR ANY", -224}, {"ACKN NO", -224}, {"QUAL BIG", -224}, {"PATT:ADDR 128", -222}, {"PATT:ADDR -2", -222},
        {"PATT:ADDR", -109}, {"PATT:ADDR X", -104}, {"PATT:ADDR 0x", -104}, {"PATT:ADDR 0xG", -104}, {"PATT:DATA 256", -222},
        {"PATT:DATA #H100000000", -222}, {"PATT:DATA:MASK -1", -222}, {"PATT:DATA:MASK 256", -222}, {"PATT:ADDR:MASK 128", -222},
        {"BYTE 0", -222}, {"BYTE 4097", -222}, {"BYTE", -109}, {"BYTE X", -104}};
    for (unsigned i = 0; i < COUNT(bad); i++) {
        char cmd[80] = ":TRIGger:I2C:";
        int e = scpi_err(strcat(cmd, bad[i].cmd));
        CHECK(e == bad[i].err, "%s: %d", bad[i].cmd, e);
    }
    // The names before 0.26.0, and Keysight's word for I2C, are none of ours
    CHECK(scpi_err(":SBUS1:MODE IIC") == -113 && scpi_err(":SBUS1:IIC:TRIG:TYPE STOP") == -113);
    CHECK(scpi_err(":TRIG:IIC:TYPE STOP") == -113 && scpi_err("TRIG:MODE IIC") == -224 && scpi_err("TRIG:MODE SBUS1") == -224);
    // Settings changed while Edge triggers write nothing
    unsigned was = starts;
    scpi(T "TYPE DATA;:" T "PATT:DATA 7");
    CHECK(starts == was && (fpga_read(0x30) & 0x70) == 0);
    gw_close();
}

int main(int argc, char **argv) {
    static const struct { const char *name; void (*run)(void); } tests[] = {
        {"events", events}, {"patterns", patterns}, {"lines", lines}, {"settings", settings}, {"idle", idle}, {"refused", refused}, {"words", words}};
    for (unsigned i = 0; i < COUNT(tests); i++) {
        for (int a = 1; a < argc || argc == 1; a++) {
            if (argc > 1 && strcmp(argv[a], tests[i].name)) continue;
            tests[i].run();
            decode_defaults();
            break;
        }
    }
    printf("gw_i2c: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
