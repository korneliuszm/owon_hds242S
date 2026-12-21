// Host test of src/decode_scpi.c with scpi.c and the decoders, on a fake deepread.c, scope.c and usb.c:
// command names, reply formats, settings and the screen labels.
#include <stdio.h>
#include <string.h>

#include "decode_scpi.h"
#include "autouart_app.h"
#include "deepread.h"
#include "scope.h"
#include "scpi.h"
#include "synth.h"
#include "ui/scope_screen.h"
#include "usb.h"

static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

// --- fakes ---------------------------------------------------------------------------------------------

static int8_t rec[2][DEEP_LEN], buf[DEEP_LEN];
static bool logging;
bool dlog_app_on(void) { return logging; }
bool scope_relay_pulsing(void) { return false; }
static bool fail_read, tx_busy, was_held;
static unsigned holds, resumes, reads;

int8_t *deep_buffer(void) { return buf; }
int deep_read(int ch, int8_t *dst, unsigned n) {
    reads++;
    if (fail_read) return -1;
    memcpy(dst, rec[ch - 1], n);
    return (int)n;
}
bool deep_hold(void) {
    holds++;
    return true;
}
void deep_resume(bool r) {
    resumes++;
    was_held = r;
}
static uint32_t rate = 500000;
static struct scope_channel chans[2] = {{.on = true, .range = 6, .rec_range = 6, .probe = 10},
                                        {.on = true, .range = 6, .rec_range = 6, .probe = 10}};
void scope_channel(int ch, struct scope_channel *c) { *c = chans[ch - 1]; }
uint32_t scope_range_mv(int r) {
    static const uint32_t mv[] = {10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000};
    return mv[r];
}
void scope_window(struct scope_window *w) { *w = (struct scope_window){852, 20, 300, rate, 8000, false, -147, 3967, 4031, 4033, 0}; }
bool usb_tx_busy(void) { return tx_busy; }
static bool acq_running = true;
void scope_info(struct scope_info *si) {
    memset(si, 0, sizeof *si);
    si->running = acq_running;
}
static struct deep_info dinfo = {.start_us = 1000, .ready_us = 41000};
const struct deep_info *deep_stats(void) { return &dinfo; }

static unsigned taps;
static struct decode_tap last_tap;
static struct dec_item tap_items[16];
static void on_tap(const struct decode_tap *t) {
    taps++;
    last_tap = *t;
    memcpy(tap_items, t->item, sizeof tap_items[0] * (t->n < 16U ? t->n : 16U));
}

// --- helpers -------------------------------------------------------------------------------------------

static char reply[600];
static size_t reply_len;

static bool exec(const char *line, scpi_out_t *out) {  // scpi_execute parses in place
    static char lb[SCPI_LINE_MAX + 1];
    size_t n = strlen(line);
    if (n >= sizeof lb) return false;
    memcpy(lb, line, n + 1);
    return scpi_execute(lb, n, out);
}

static const char *q(const char *line) {
    static char tb[512];
    scpi_out_t out = {.buf = tb, .cap = sizeof tb};
    if (!exec(line, &out)) return "";
    reply_len = 0;
    memcpy(reply, tb, out.len);
    reply_len = out.len;
    if (out.ext && reply_len + out.ext_len < sizeof reply) {
        memcpy(reply + reply_len, out.ext, out.ext_len);
        reply_len += out.ext_len;
    }
    if (out.tail_nl) reply[reply_len++] = '\n';
    if (reply_len && reply[reply_len - 1] == '\n') reply_len--;
    reply[reply_len] = 0;
    return reply;
}

#define CHECK_Q(cmd, want)                                                                     \
    do {                                                                                       \
        const char *got_ = q(cmd);                                                             \
        checks++;                                                                              \
        if (strcmp(got_, (want)) != 0) {                                                       \
            failures++;                                                                        \
            printf("%s:%d: %s -> \"%s\", want \"%s\"\n", __FILE__, __LINE__, cmd, got_, want); \
        }                                                                                      \
    } while (0)

#define CHECK_STR(got, want)                                                       \
    do {                                                                           \
        const char *g_ = (got);                                                    \
        checks++;                                                                  \
        if (strcmp(g_, (want)) != 0) {                                             \
            failures++;                                                            \
            printf("%s:%d: \"%s\", want \"%s\"\n", __FILE__, __LINE__, g_, want); \
        }                                                                          \
    } while (0)

static void set(const char *line) {
    scpi_out_t out = {.buf = reply, .cap = sizeof reply};
    exec(line, &out);
    int e = scpi_error_pop();
    CHECK(e == 0);
    if (e) printf("  %s: error %d\n", line, e);
}

static void uart_record(int ch, float spb, const char *text, int parity) {
    struct synth y;
    synth_init(&y, rec[ch - 1], DEEP_LEN, -30, 30, spb / 4, 3);
    synth_hold(&y, 1, 100);
    for (const char *c = text; *c; c++) synth_uart(&y, spb, (uint8_t)*c, 8, parity, 1);
    synth_hold(&y, 1, DEEP_LEN);
}

static bool gate_closed(void) { return false; }

static struct synth ya, yb;
static void both(int a, int b, float d) {
    synth_hold(&ya, a, d);
    synth_hold(&yb, b, d);
}

// DEC:PROT <p>, the screen's capture, then DEC:DATA?: the items' text column joined by spaces ("48 69 0A"), "NONE" for none, "error" for NAN
static char dec_text[256], dec_rows[512];
static const char *dec(const char *proto) {
    char line[48];
    snprintf(line, sizeof line, ":DECode:PROTocol %s", proto);
    set(line);
    decode_capture();  // as the scope screen does every DECODE_MS while a protocol is on
    const char *r = q(":DECode:DATA?");
    if (!strncmp(r, "NAN", 3)) return "error";
    if (r[0] != '#') return "bad block";
    int d = r[1] - '0';
    const char *p = r + 2 + d;
    size_t t = 0, w = 0;
    dec_text[0] = dec_rows[0] = 0;
    while (*p) {  // "start,end,value,flags,text\n"
        const char *e = strchr(p, '\n');
        if (!e) e = p + strlen(p);
        const char *last = p;
        for (const char *c = p; c < e; c++)
            if (*c == ',') last = c + 1;
        t += (size_t)snprintf(dec_text + t, sizeof dec_text - t, "%s%.*s", t ? " " : "", (int)(e - last), last);
        w += (size_t)snprintf(dec_rows + w, sizeof dec_rows - w, "%s%.*s", w ? ";" : "", (int)(last - 1 - p), p);
        p = *e ? e + 1 : e;
    }
    return t ? dec_text : "NONE";
}

// The decode table's Data cell (scope_ui.c fills it with decode_item_text): each protocol's longest text whole, and
// no value and flags of any protocol longer than the cell (an overflow empties it)
static void test_table_cell(void) {
    static const struct {
        enum decode_proto p;
        uint32_t v;
        unsigned f;
        const char *want;
    } longest[] = {
        {DECODE_UART, 0x48, DEC_F_FRAMING | DEC_F_PARITY, "48!?"},
        {DECODE_I2C, 0xA1, DEC_F_START | DEC_F_ADDR | DEC_F_READ | DEC_F_ACK | DEC_F_STOP, "S50R+P"},
        {DECODE_SPI, 0xA5, DEC_F_FRAMING, "A5!"},
        {DECODE_LIN, 0x92, DEC_F_ADDR | DEC_F_FRAMING | DEC_F_PARITY, "ID12!?"},
        {DECODE_CAN, 0x1ABCDEF0, DEC_F_ADDR | DEC_F_EXT | DEC_F_READ | DEC_F_FRAMING | DEC_F_PARITY, "ID1ABCDEF0R!?"},
        {DECODE_CAN, 0x1ABCDEF0, DEC_F_ADDR | DEC_F_EXT | DEC_F_FD, "FD1ABCDEF0"},
        {DECODE_CAN, 0x1ABCDE, DEC_F_STOP | DEC_F_FD | DEC_F_FRAMING | DEC_F_PARITY, "CK1ABCDE-!?"},
        {DECODE_MODBUS, 0x8776, DEC_F_STOP | DEC_F_FRAMING | DEC_F_PARITY, "CK8776!?"},
        {DECODE_ONEWIRE, 0x5A, DEC_F_STOP | DEC_F_FRAMING | DEC_F_PARITY, "CK5A!?"},
        {DECODE_MDIO, 0x0C | 1U << 8 | 1U << 16, DEC_F_ADDR | DEC_F_EXT | DEC_F_FRAMING, "X0C.01:1!"},
        {DECODE_MDIO, 0xFFFF, DEC_F_FRAMING, "FFFF-!"},
        {DECODE_IR, 0x800F0412, DEC_F_STOP | DEC_F_EXT | IR_RC6 << IR_KIND_SHIFT | 3U << IR_BYTES_SHIFT | DEC_F_PARITY |
                                    DEC_F_FRAMING, "800F0412?!"},
        {DECODE_IR, 0x00451234, DEC_F_STOP | DEC_F_EXT | DEC_F_PARITY | DEC_F_FRAMING, "1234.45?!"},
        {DECODE_IR, IR_RC6 | 1U << 8 | 6U << 12 | 32U << 16, DEC_F_START, "RC6M6T"},
        {DECODE_WS2812, 255U << 24 | 0xFF8000, DEC_F_PARITY | DEC_F_FRAMING, "255:FF8000?!"},
    };
    ui_dec_row_t row;
    for (size_t i = 0; i < sizeof longest / sizeof longest[0]; i++) {
        struct dec_item it = {0, 10, longest[i].v, (uint16_t)longest[i].f};
        decode_item_text(row.data, sizeof row.data, &it, longest[i].p);
        CHECK_STR(row.data, longest[i].want);
    }
    static const uint32_t values[] = {0, 0xFFFFFFFF};  // the digits are fixed widths or grow with the value
    unsigned worst = 0;
    for (int p = DECODE_UART; p < DECODE_PROTOS; p++) {
        for (unsigned f = 0; f <= 0xFFFF; f++) {
            for (size_t k = 0; k < sizeof values / sizeof values[0]; k++) {
                struct dec_item it = {0, 10, values[k], (uint16_t)f};
                char wide[32];
                decode_item_text(wide, sizeof wide, &it, (enum decode_proto)p);
                decode_item_text(row.data, sizeof row.data, &it, (enum decode_proto)p);
                size_t n = strlen(wide);
                if (n > worst) worst = (unsigned)n;
                if (!n || strcmp(row.data, wide) != 0) {
                    CHECK_STR(row.data, wide);
                    return;
                }
            }
        }
    }
    CHECK(worst == sizeof row.data - 1);  // 13: "ID" or "CK", eight digits, "R" or "-", "!?"
}

int main(void) {
    test_table_cell();
    scpi_init("0", "t");
    decode_scpi_register();

    CHECK_Q(":DECode:PROTocol?", "OFF");
    CHECK_Q(":DECode:UART:BAUD?", "AUTO");
    CHECK_Q(":DECode:UART:BITS?", "8");
    CHECK_Q(":DECode:UART:PARity?", "NONE");
    CHECK_Q(":DECode:UART:STOP?", "1");
    CHECK_Q(":DECode:STATe?", "0");
    CHECK_Q(":DECode:UART:SOURce?", "CHAN1");
    CHECK_Q(":DECode:UART:POLarity?", "NORM");

    // UART at 9600 baud, 500 kS/s: detected
    uart_record(1, 500000.0f / 9600, "Hi!\n", 0);
    CHECK_STR(dec("UART"), "48 69 21 0A");
    CHECK_STR(dec_rows, "110,629,48,0;630,1149,69,0;1151,1670,21,0;1671,2190,0A,0");
    CHECK_Q(":DECode:PROTocol?", "UART");
    CHECK_Q(":DECode:STATe?", "1");
    CHECK_Q(":DECode:RESult?", "OK,UART,4,500000,9600,-33,33,0,0,0");
    // Shown as ASCII (CR, LF, SP and NUL by name, a comma in hex: the reply is CSV) or decimal; the value column stays hex
    CHECK_Q(":DECode:UART:RADix?", "HEX");
    set(":DECode:UART:RADix ASCii");
    CHECK_Q(":DECode:UART:RADix?", "ASC");
    CHECK_STR(dec("UART"), "H i ! LF");
    CHECK_STR(dec_rows, "110,629,48,0;630,1149,69,0;1151,1670,21,0;1671,2190,0A,0");
    set(":DECode:UART:RADix DEC");
    CHECK_STR(dec("UART"), "72 105 33 10");
    q(":DECode:UART:RADix OCT");
    CHECK(scpi_error_pop() == SCPI_ERR_ILLEGAL_VALUE);
    uart_record(1, 500000.0f / 9600, "a, \r", 0);
    set(":DECode:UART:RADix ASC");
    CHECK_STR(dec("UART"), "a 2C SP CR");
    {
        char t[12];
        struct dec_label lab = {.value = ',', .flags = 0};
        decode_label_text(t, sizeof t, &lab, DECODE_UART);
        CHECK(!strcmp(t, ","));  // the strip isn't CSV
        lab.value = 0x7F;
        decode_label_text(t, sizeof t, &lab, DECODE_UART);
        CHECK(!strcmp(t, "7F"));
    }
    set(":DECode:UART:RADix HEX");
    uart_record(1, 500000.0f / 9600, "Hi!\n", 0);
    CHECK_STR(dec("UART"), "48 69 21 0A");
    set(":DECode:STATe OFF");
    CHECK_Q(":DECode:PROTocol?", "OFF");
    q(":DECode:DATA?");
    CHECK(scpi_error_pop() == -221);
    set(":DECode:STATe ON");  // the protocol it had
    CHECK_Q(":DECode:PROTocol?", "UART");
    CHECK_Q(":DECode:DATA?", "NAN");  // a setting changed: no result until the next decode
    CHECK(scpi_error_pop() == -230);
    CHECK_Q(":DECode:RESult?", "NONE,UART,4,500000,9600,-33,33,0,0,0");

    // Set baud, 8E1 with a wrong-parity source (odd), on CH2
    uart_record(2, 500000.0f / 19200, "OK", 1);
    set(":DECode:UART:BAUD 19200");
    set(":DEC:UART:PAR EVEN");
    set(":DECode:UART:SOURce CHANnel2");
    CHECK_STR(dec("UART"), "4F? 4B?");
    set(":DECode:UART:PARity ODD");
    CHECK_STR(dec("UART"), "4F 4B");
    CHECK_Q(":DECode:UART:BAUD?", "19200");
    q(":DECode:UART:BITS 9");
    CHECK(scpi_error_pop() == -222);
    q(":DECode:UART:STOP 1.5");
    CHECK(scpi_error_pop() == -241);
    q(":DECode:UART:PARity MARK");
    CHECK(scpi_error_pop() == -241);
    q(":DECode:UART:PARity MAYBE");
    CHECK(scpi_error_pop() == SCPI_ERR_ILLEGAL_VALUE);

    // Too few samples per bit: NONE, status SLOW
    set(":DECode:UART:BAUD 200000");
    CHECK_STR(dec("UART"), "NONE");
    CHECK_Q(":DECode:RESult?", "SLOW,UART,0,500000,200000,-33,33,0,0,0");
    set(":DECode:UART:BAUD AUTO");

    // Inverted line on CH1
    set(":DECode:UART:SOURce CHAN1");
    set(":DECode:UART:PARity NONE");
    uart_record(1, 26.0f, "Z", 0);
    for (unsigned i = 0; i < DEEP_LEN; i++) rec[0][i] = (int8_t)-rec[0][i];
    set(":DECode:UART:POLarity INVerted");
    CHECK_STR(dec("UART"), "5A");
    set(":DECode:UART:POLarity NORMal");
    // RS-232: the same inverted line, whatever the UART polarity says; the UART settings and baud apply
    CHECK_STR(dec("RS232"), "5A");
    CHECK_Q(":DECode:PROTocol?", "RS232");
    CHECK_Q(":DECode:RESult?", "OK,RS232,1,500000,19200,-33,33,0,0,0");
    set(":DECode:UART:POLarity INVerted");
    CHECK_STR(dec("RS232"), "5A");
    set(":DECode:UART:POLarity NORMal");
    set(":DECode:STATe OFF");
    set(":DECode:STATe ON");
    CHECK_Q(":DECode:PROTocol?", "RS232");  // DEC:STAT ON gives RS-232 back

    // RS-485 on CH1 - CH2: B the complement of A, at its own V/div and position
    CHECK_Q(":DECode:RS485:SOURce?", "DIFF");
    CHECK_Q(":DECode:RS485:POLarity?", "NORM");
    uart_record(1, 26.0f, "Hi", 0);
    for (unsigned i = 0; i < DEEP_LEN; i++) rec[1][i] = (int8_t)-rec[0][i];
    unsigned holds0 = holds;
    CHECK_STR(dec("RS485"), "48 69");
    CHECK(holds == holds0 + 1 && resumes == holds);  // both channels from one record
    CHECK_Q(":DECode:RESult?", "OK,RS485,2,500000,19200,-33,33,0,0,0");
    chans[1].rec_range = 7, chans[1].pos = 12;  // CH2 at 2 V/div, 12 counts up: half the counts, shifted
    for (unsigned i = 0; i < DEEP_LEN; i++) rec[1][i] = (int8_t)(-rec[0][i] / 2 + 12);
    CHECK_STR(dec("RS485"), "48 69");
    chans[1].rec_range = 6, chans[1].pos = 0;
    for (unsigned i = 0; i < DEEP_LEN; i++) rec[1][i] = (int8_t)-rec[0][i];
    set(":DECode:RS485:POLarity INVerted");  // the pair swapped: A - B idles low
    memcpy(rec[1], rec[0], DEEP_LEN);
    for (unsigned i = 0; i < DEEP_LEN; i++) rec[0][i] = (int8_t)-rec[1][i];
    CHECK_STR(dec("RS485"), "48 69");
    CHECK_Q(":DECode:RS485:POLarity?", "INV");
    // A receiver's RO on CH2: one channel, the UART source; the polarity is still RS-485's
    set(":DECode:RS485:SOURce CHANnel2");
    CHECK_Q(":DECode:RS485:SOURce?", "CHAN2");
    CHECK_Q(":DECode:UART:SOURce?", "CHAN2");
    for (unsigned i = 0; i < DEEP_LEN; i++) rec[1][i] = (int8_t)-rec[1][i];  // CH2 now idles low
    CHECK_STR(dec("RS485"), "48 69");
    set(":DECode:RS485:POLarity NORMal");
    set(":DECode:RS485:SOURce DIFF");
    CHECK_Q(":DECode:RS485:SOURce?", "DIFF");
    q(":DECode:RS485:SOURce CHANnel3");
    CHECK(scpi_error_pop() == -224);
    set(":DECode:UART:SOURce CHAN1");

    // LIN on CH1 at 19200: ID 0x12 with "Hi", enhanced checksum ~(0x92 + 0x48 + 0x69 - 255) = BB
    {
        struct synth y;
        float bit = 500000.0f / 19200;
        synth_init(&y, rec[0], DEEP_LEN, -30, 30, bit / 4, 3);
        synth_hold(&y, 1, 100);
        synth_hold(&y, 0, 13 * bit);
        synth_hold(&y, 1, bit);
        static const uint8_t bytes[] = {0x55, 0x92, 0x48, 0x69, 0xBB};
        for (unsigned i = 0; i < sizeof bytes; i++) synth_uart(&y, bit, bytes[i], 8, 0, 1);
        synth_hold(&y, 1, DEEP_LEN);
    }
    CHECK(lin_pid(0x12) == 0x92);
    set(":DECode:LIN:BAUD 19200");
    CHECK_Q(":DECode:UART:BAUD?", "19200");  // one setting
    CHECK_STR(dec("LIN"), "ID12 48 69 CKBB");
    CHECK_Q(":DECode:RESult?", "OK,LIN,4,500000,19200,-33,33,0,0,0");
    CHECK_Q(":DECode:LIN:CHECksum?", "ENH");
    set(":DECode:LIN:CHECksum CLASsic");
    CHECK_STR(dec("LIN"), "ID12 48 69 CKBB?");
    set(":DECode:LIN:CHEC ENH");
    CHECK_Q(":DECode:LIN:LENGth? 18", "0");
    CHECK_Q(":DECode:LIN:LENGth? 60", "8");
    set(":DECode:LIN:LENGth 18,1");  // one data byte: the second is taken for the checksum, and it's wrong
    CHECK_Q(":DECode:LIN:LENG? 18", "1");
    CHECK_STR(dec("LIN"), "ID12 48 CK69? BB!");
    set(":DECode:LIN:LENGth 18,0");
    q(":DECode:LIN:LENGth 64,1");
    CHECK(scpi_error_pop() == -222);
    q(":DECode:LIN:LENGth 18,9");
    CHECK(scpi_error_pop() == -222);
    q(":DECode:LIN:LENGth 18");
    CHECK(scpi_error_pop() == -109);
    CHECK_Q(":DECode:LIN:SOURce?", "CHAN1");
    set(":DECode:UART:BAUD AUTO");
    CHECK_STR(dec("LIN"), "ID12 48 69 CKBB");  // the rate detected

    // CAN at 50 kbit/s (10 samples a bit): a transceiver's RXD on CH1, then CANH - CANL
    static const uint8_t hi[] = {0x48, 0x69};
    {
        struct synth y;
        synth_init(&y, rec[0], DEEP_LEN, -30, 30, 2, 3);
        synth_hold(&y, 1, 100);
        for (int i = 0; i < 3; i++) synth_can(&y, 10, 0x123, hi, 2, (struct synth_can_opt){0});
        synth_can(&y, 10, 0x1ABCDEF0, NULL, 0, (struct synth_can_opt){.ext = true, .rtr = true, .no_ack = true});
        synth_hold(&y, 1, DEEP_LEN);
    }
    CHECK_Q(":DECode:CAN:SOURce?", "CHAN1");
    CHECK_Q(":DECode:CAN:BITRate?", "AUTO");
    CHECK_Q(":DECode:CAN:SAMPlepoint?", "75.0");
    {
        const char *t = dec("CAN");  // the rate detected
        CHECK(!strncmp(t, "ID123 48 69 CK", 14) && strstr(t, "ID1ABCDEF0R CK") && !strchr(t, '?') && !strchr(t, '!'));
        CHECK(strchr(t, '-') && !strchr(strchr(t, '-') + 1, '-'));  // only the last frame went unacknowledged
    }
    CHECK_Q(":DECode:RESult?", "OK,CAN,14,500000,50000,-33,33,0,0,0");
    set(":DECode:CAN:BITRate 50000");
    set(":DECode:CAN:SAMP 60");
    CHECK_Q(":DECode:CAN:SAMP?", "60.0");
    CHECK(!strncmp(dec("CAN"), "ID123 48 69 CK", 14));
    CHECK_Q(":DECode:UART:BAUD?", "AUTO");  // CAN's rate is its own
    CHECK(decode_baud() == 50000);
    q(":DECode:CAN:BITRate 4000");
    CHECK(scpi_error_pop() == -222);
    q(":DECode:CAN:SAMP 95");
    CHECK(scpi_error_pop() == -222);
    set(":DECode:CAN:SAMP 75");
    for (unsigned i = 0; i < DEEP_LEN; i++) rec[1][i] = (int8_t)(rec[0][i] / 2);  // CANL: half of it, idle 0
    for (unsigned i = 0; i < DEEP_LEN; i++) rec[0][i] = (int8_t)-rec[1][i];      // CANH: its mirror
    set(":DECode:CAN:SOURce DIFF");
    CHECK_Q(":DECode:CAN:SOURce?", "DIFF");
    CHECK(!decode_rx());
    CHECK(!strncmp(dec("CAN"), "ID123 48 69 CK", 14));
    set(":DECode:CAN:SOURce CHAN1");
    CHECK(decode_rx());
    set(":DECode:CAN:BITRate AUTO");

    // CAN FD: OpenOSC's DEC:PROT CANFD is CAN; the data phase's rate and sample point; an FD frame at 50 k / 125 k
    set(":DECode:PROTocol CANFD");
    CHECK_Q(":DECode:PROTocol?", "CAN");
    CHECK_Q(":DECode:CAN:FD:BITRate?", "2000000");
    CHECK_Q(":DECode:CAN:FD:SAMPlepoint?", "75.0");
    set(":DECode:CAN:FD:BITRate 125000");
    set(":DECode:CAN:BITRate 50000");
    q(":DECode:CAN:FD:BITRate 40000");  // below the nominal rate
    CHECK(scpi_error_pop() == -221);
    q(":DECode:CAN:BITRate 200000");  // above the data phase's
    CHECK(scpi_error_pop() == -221);
    q(":DECode:CAN:FD:BITRate 20000000");
    CHECK(scpi_error_pop() == -222);
    {
        struct synth y;
        synth_init(&y, rec[0], DEEP_LEN, -30, 30, 1, 3);
        synth_hold(&y, 1, 200);
        synth_can_fd(&y, 10, 4, 0x2A, hi, 2, (struct synth_fd_opt){.brs = true});
        synth_hold(&y, 1, DEEP_LEN);
    }
    {
        const char *t = dec("CAN");
        CHECK(!strncmp(t, "FD02A 48 69 CK", 14) && !strchr(t, '?') && !strchr(t, '!') && !strchr(t, '-'));
    }
    set(":DECode:CAN:FD:BITRate 2000000");
    set(":DECode:CAN:BITRate AUTO");

    // Modbus RTU at 19200 8N1 from a receiver's RO on CH1 (RS-485's input): a read request, its CRC 0x8776
    {
        static const uint8_t req[] = {0x11, 0x03, 0x00, 0x6B, 0x00, 0x03, 0x76, 0x87};
        struct synth y;
        float bit = 500000.0f / 19200;
        synth_init(&y, rec[0], DEEP_LEN, -30, 30, bit / 4, 3);
        synth_hold(&y, 1, 1200);
        for (unsigned i = 0; i < sizeof req; i++) synth_uart(&y, bit, req[i], 8, 0, 1);
        synth_hold(&y, 1, DEEP_LEN);
    }
    set(":DECode:RS485:SOURce CHANnel1");
    set(":DECode:UART:BAUD 19200");
    set(":DECode:UART:PARity NONE");
    CHECK_STR(dec("MODBUS"), "A11 F03 00 6B 00 03 CK8776");
    CHECK_Q(":DECode:RESult?", "OK,MODBUS,7,500000,19200,-33,33,0,0,0");
    CHECK(decode_rx());
    // the decode log's tap: one call a successful capture, with the frame's items and the stamps of the read
    decode_set_tap(on_tap);
    CHECK_STR(dec("MODBUS"), "A11 F03 00 6B 00 03 CK8776");
    CHECK(taps == 1 && last_tap.proto == DECODE_MODBUS && last_tap.n == 7 && last_tap.raw == 8 && last_tap.samples == 8000 &&
          last_tap.baud == 19200 && last_tap.ready_us == 41000 && last_tap.start_us == 1000 && last_tap.running &&
          last_tap.fmt.bits == 8 && last_tap.rate_hz == 500000.0 && (tap_items[6].flags & DEC_F_STOP));
    acq_running = false;
    CHECK_STR(dec("MODBUS"), "A11 F03 00 6B 00 03 CK8776");
    CHECK(taps == 2 && !last_tap.running);  // a stopped scope decodes the same record again: the tap is told
    acq_running = true;
    fail_read = true;
    decode_capture();
    fail_read = false;
    CHECK(taps == 2);  // no tap for a capture that failed
    decode_set_tap(NULL);
    set(":DECode:RS485:SOURce DIFF");
    set(":DECode:UART:BAUD AUTO");

    // 1-Wire on CH1 at 500 kSa/s: a reset answered, Skip ROM, Convert T; one unanswered
    {
        struct synth y;
        synth_init(&y, rec[0], DEEP_LEN, -30, 30, 1, 3);
        synth_hold(&y, 1, 100);
        synth_ow_reset(&y, 0.5f, true);
        synth_ow_byte(&y, 0.5f, 0xCC);
        synth_ow_byte(&y, 0.5f, 0x44);
        synth_ow_reset(&y, 0.5f, false);
        synth_hold(&y, 1, DEEP_LEN);
    }
    CHECK_STR(dec("ONEWIRE"), "RST CCC 44 RST-");
    CHECK_Q(":DECode:RESult?", "OK,ONEWIRE,4,500000,0,-33,33,0,0,0");

    // IR on CH1 at 50 kSa/s: NEC, RC-5 with its toggle bit, RC-6 mode 0
    {
        struct synth y;
        synth_init(&y, rec[0], DEEP_LEN, -30, 30, 1, 3);
        synth_hold(&y, 1, 100);
        synth_nec(&y, 0.05f, false, 0x00U | 0xFFU << 8 | 0x45U << 16 | 0xBAU << 24);
        synth_rc5(&y, 0.05f, 1, 0x05, 0x35);
        synth_rc6(&y, 0.05f, 0, 0, 0x000C, 16);
        synth_hold(&y, 1, DEEP_LEN);
    }
    rate = 50000;
    CHECK_STR(dec("IR"), "NEC 00.45 RC5T 05.35 RC6 00.0C");
    CHECK_Q(":DECode:RESult?", "OK,IR,6,50000,0,-33,33,0,0,0");

    // WS2812 on CH1 at 20 MSa/s: a reset, two LEDs
    {
        struct synth y;
        synth_init(&y, rec[0], DEEP_LEN, -30, 30, 1, 3);
        synth_hold(&y, 0, 1200);
        synth_ws2812(&y, 20, 0xFF8000, 24);
        synth_ws2812(&y, 20, 0x000010, 24);
        synth_hold(&y, 0, DEEP_LEN);
    }
    rate = 20000000;
    CHECK_STR(dec("WS2812"), "1:FF8000 2:000010");
    CHECK_Q(":DECode:RESult?", "OK,WS2812,2,20000000,0,-33,33,0,0,0");

#ifdef BOARD_HDS242S_V12
    // V12: a record over 350 ms (8000 samples at 10 kSa/s: 0.8 s, 50 ms/div) is too slow without a read, as the read
    // would hold the scope that long; 20 ms/div's 320 ms still reads
    rate = 10000;
    unsigned was = reads;
    CHECK_STR(dec("IR"), "NONE");
    CHECK(reads == was);
    CHECK_Q(":DECode:RESult?", "SLOW,IR,0,10000,0,0,0,0,0,0");
    rate = 25000;
    dec("IR");
    CHECK(reads > was);
#endif
    rate = 500000;

    // The strip's labels: DEC:DATA?'s text without marks (errors are drawn red), I2C without S, ACK and P
    {
        char t[12];
        struct dec_label lab = {.value = 0x92, .flags = DEC_F_ADDR | DEC_F_PARITY};
        decode_label_text(t, sizeof t, &lab, DECODE_LIN);
        CHECK(!strcmp(t, "ID12"));
        lab = (struct dec_label){.value = 0xBB, .flags = DEC_F_STOP};
        decode_label_text(t, sizeof t, &lab, DECODE_LIN);
        CHECK(!strcmp(t, "CKBB"));
        lab = (struct dec_label){.value = 0xA1, .flags = DEC_F_ADDR | DEC_F_READ | DEC_F_START | DEC_F_ACK};
        decode_label_text(t, sizeof t, &lab, DECODE_I2C);
        CHECK(!strcmp(t, "50R"));
        lab = (struct dec_label){.value = 0x48, .flags = DEC_F_FRAMING};
        decode_label_text(t, sizeof t, &lab, DECODE_UART);
        CHECK(!strcmp(t, "48"));
    }

    // No signal, read failure, busy
    memset(rec[0], 3, DEEP_LEN);
    CHECK_STR(dec("UART"), "NONE");
    CHECK_Q(":DECode:RESult?", "NOSIGNAL,UART,0,500000,0,3,3,0,0,0");
    fail_read = true;
    CHECK_STR(dec("UART"), "error");
    CHECK(scpi_error_pop() == -230);
    fail_read = false;
    tx_busy = true;
    CHECK(decode_capture() == -1);
    tx_busy = false;

    // I2C: SDA on CH1, SCL on CH2; a write of 0x12 to 0x50, STOP
    synth_init(&ya, rec[0], DEEP_LEN, -40, 40, 1, 2);
    synth_init(&yb, rec[1], DEEP_LEN, -40, 40, 1, 2);
    both(1, 1, 20);
    both(0, 1, 5);
    both(0, 0, 5);
    unsigned bytes[] = {0x50 << 1, 0x12};
    for (int b = 0; b < 2; b++) {
        for (int k = 7; k >= -1; k--) {
            int v = k >= 0 ? (int)(bytes[b] >> k & 1U) : 0;
            both(v, 0, 5);
            both(v, 1, 10);
            both(v, 0, 5);
        }
    }
    both(0, 1, 5);
    both(1, 1, DEEP_LEN);
    holds = resumes = 0;
    CHECK_STR(dec("I2C"), "S50W+ 12+P");
    CHECK_STR(dec_rows, "36,205,A0,52;216,385,12,24");  // flags: START|ADDR|ACK = 0x34, ACK|STOP = 0x18
    CHECK(holds == 1 && resumes == 1 && was_held);
    set(":DECode:I2C:SDA CHANnel2");  // swapped: garbage or nothing, but no crash
    dec("I2C");
    set(":DECode:I2C:SDA CHANnel1");
    CHECK_Q(":DECode:I2C:SDA?", "CHAN1");

    // MDIO: MDC on CH1 (the UART source), MDIO on CH2; a read of PHY 0Ch's register 01h, a write no PHY could refuse
    synth_init(&ya, rec[0], DEEP_LEN, -40, 40, 0.5f, 2);
    synth_init(&yb, rec[1], DEEP_LEN, -40, 40, 0.5f, 2);
    both(1, 1, 20);
    synth_mdio(&ya, &yb, 4, 32, 1, 2, 0x0C, 0x01, 0, 0x7849);
    synth_mdio(&ya, &yb, 4, 1, 1, 1, 0x0C, 0x00, 2, 0x1200);
    synth_mdio(&ya, &yb, 4, 1, 1, 2, 0x03, 0x02, 3, 0xFFFF);
    both(1, 1, DEEP_LEN);
    set(":DECode:UART:SOURce CHANnel1");
    CHECK_STR(dec("MDIO"), "R0C.01 7849 W0C.00 1200 R03.02 FFFF-");
    CHECK_Q(":DECode:RESult?", "OK,MDIO,6,500000,0,-42,42,-42,42,0");

    // SPI mode 0 on CLK CH1, data CH2: A5 3C
    synth_init(&ya, rec[0], DEEP_LEN, -40, 40, 0, 0);
    synth_init(&yb, rec[1], DEEP_LEN, -40, 40, 0, 0);
    both(0, 0, 30);
    unsigned w[] = {0xA5, 0x3C};
    for (int i = 0; i < 2; i++) {
        for (int k = 7; k >= 0; k--) {
            both(0, (int)(w[i] >> k & 1U), 4);
            both(1, (int)(w[i] >> k & 1U), 4);
        }
        both(0, 0, 50);
    }
    both(0, 0, DEEP_LEN);
    CHECK_STR(dec("SPI"), "A5 3C");
    set(":DECode:SPI:BITOrder LSBFirst");
    CHECK_Q(":DECode:SPI:BITOrder?", "LSBF");
    CHECK_STR(dec("SPI"), "A5 3C");  // A5 and 3C are their own bit reverses

    set(":DECode:SPI:BITOrder MSBF");
    CHECK_Q(":DECode:SPI:SCLK?", "CHAN1");
    set(":DECode:SPI:MODE 1");
    CHECK_Q(":DECode:SPI:MODE?", "1");
    dec("SPI");  // sampled on the falling edge: shifted by half a bit, no check of the values
    q(":DECode:SPI:MODE 4");
    CHECK(scpi_error_pop() == -222);
    set(":DECode:SPI:MODE 0");

    // Screen labels from the last capture (two SPI words at samples 30-90 and 140-200: before the window)
    struct dec_label l[4];
    CHECK(decode_labels(l, 4) == 0);
    uart_record(1, 500000.0f / 9600, "UUUUUUUUUUUU", 0);
    set(":DECode:PROTocol UART");
    CHECK(decode_capture() == 12);
    unsigned nl = decode_labels(l, 4);
    // Frame 630-1149 starts before the window (852): cut, columns 0-14; back to back, the next shares column 14
    CHECK(nl == 4 && l[0].cut_left && l[0].x0 == 0 && l[0].x1 == 14 && l[1].x0 == 14 && l[1].x1 == 40);

    // Gate closed (the meter screen holds the buffer): no read, decode or list touches it
    decode_scpi_gate(gate_closed);
    unsigned before = reads;
    buf[0] = 42;
    CHECK_STR(dec("UART"), "error");
    CHECK(scpi_error_pop() == -230);
    CHECK(decode_capture() < 0 && reads == before && buf[0] == 42);
    decode_scpi_gate(NULL);
    CHECK_Q(":DECode:PROTocol?", "UART");  // settings still answer

    // OpenOSC's protocols we have not built (MAVLINK, SBUS, CRSF, DSHOT since OpenOSC b71adb15): -224, the protocol stays
    static const char *const unbuilt[] = {"MAVLINK", "SBUS", "CRSF", "DSHOT", "DMX512"};
    for (unsigned i = 0; i < sizeof unbuilt / sizeof unbuilt[0]; i++) {
        char line[48];
        snprintf(line, sizeof line, ":DECode:PROTocol %s", unbuilt[i]);
        q(line);
        CHECK(scpi_error_pop() == -224);
        CHECK_Q(":DECode:PROTocol?", "UART");
    }

    rate = 192000;
    acq_running = false;
    uart_record(1, 20, "BOOT OK! Test 1234 abcXYZ", 0);
    set("DEC:UART:SOUR CHAN1");
    set("DEC:UART:BAUD AUTO");
    logging = true;
    CHECK(!au_start(false));
    logging = false;
    tx_busy = true;
    CHECK(!au_start(false));
    tx_busy = false;
    before = reads;
    unsigned tap_count = taps;
    set("DEC:UART:SCAN QUICK");
    CHECK_Q("DEC:UART:SCAN:STAT?", "ACQUIRE,1,0,");
    for (unsigned i = 0; i < 500; i++) au_poll(i);
    CHECK(au_status()->state == AU_READY && reads == before + 1 && taps == tap_count);
    CHECK_Q("DEC:UART:BAUD?", "AUTO");
    CHECK_Q("DEC:UART:SCAN:DATA? 1", "424F4F54204F4B2120546573");
    const char *ranked = q("DEC:UART:SCAN:RES? 1");
    unsigned measured = 0;
    CHECK(sscanf(ranked, "9600,%u,", &measured) == 1 && measured >= 9504 && measured <= 9696 &&
          strstr(ranked, ",8,NONE,1,NORM,") != NULL);
    CHECK(strstr(q("DEC:UART:SCAN:DET? 1"), "25,25,0,0") != NULL);
    CHECK(!au_apply(1, 0) && !au_apply(2, 1));
    q("DEC:UART:SCAN:APPL 1,0");
    CHECK(scpi_error_pop() == -222);
    q("DEC:UART:SCAN:APPL 2,1");
    CHECK(scpi_error_pop() == -221);
    set("DEC:UART:SCAN:APPL 1, 1");
    CHECK_Q("DEC:UART:BAUD?", "9600");
    CHECK(decode_capture() >= 0);
    const struct dec_item *preview;
    CHECK(decode_items(&preview) == 25 && preview[0].value == 'B');
    set("DEC:UART:SCAN DEEP");
    au_poll(0);
    set("DEC:UART:SOUR CHAN2");
    CHECK(!au_apply(2, 1) && au_status()->state == AU_ERROR);
    set("DEC:UART:SCAN:ABOR");
    CHECK_Q("DEC:UART:SCAN:STAT?", "IDLE,0,0,");
    fail_read = true;
    CHECK(au_start(false));
    au_poll(0);
    CHECK(au_status()->state == AU_ERROR && !au_active());
    fail_read = false;
    set("DEC:UART:SOUR CHAN1");
    acq_running = true;
    CHECK(au_start(true));
    for (unsigned i = 0; i < 500; i++) au_poll(i);
    CHECK(au_status()->state == AU_READY && au_status()->records == 3);
    dinfo.reads++;
    CHECK(!au_apply(4, 1) && au_status()->state == AU_ERROR);

    acq_running = false;
    uart_record(2, 20, "BOOT OK! Test 1234 abcXYZ", 2);
    for (unsigned i = 0; i < DEEP_LEN; i++) rec[1][i] = -rec[1][i];
    set("DEC:UART:SOUR CHAN2");
    set("DEC:UART:SCAN QUICK");
    for (unsigned i = 0; i < 500; i++) au_poll(i);
    CHECK(au_status()->state == AU_READY);
    CHECK(au_apply(5, 1));
    CHECK_Q("DEC:UART:SOUR?", "CHAN2");
    CHECK_Q("DEC:UART:PAR?", "EVEN");
    CHECK_Q("DEC:UART:POL?", "INV");
    set("DEC:UART:RAD HEX");
    CHECK_Q("DEC:UART:POL?", "INV");
    CHECK(decode_capture() >= 0);
    CHECK(decode_items(&preview) == 25 && preview[0].value == 'B' && !preview[0].flags);
    CHECK_Q("DEC:UART:STOP?", "1");
    CHECK_Q("DEC:UART:BITS?", "8");
    set("DEC:UART:BAUD AUTO");
    CHECK_Q("DEC:UART:PAR?", "EVEN");
    CHECK_Q("DEC:UART:BAUD?", "AUTO");
    set("DEC:PROT MODBUS");  // Modbus and RS-485 keep their protocol; Apply makes the scanned channel their receiver
    set("DEC:UART:SCAN QUICK");
    for (unsigned i = 0; i < 500; i++) au_poll(i);
    CHECK(au_status()->state == AU_READY);
    CHECK(au_apply(au_status()->id, 1));
    CHECK_Q("DEC:PROT?", "MODBUS");
    CHECK_Q("DEC:RS485:SOUR?", "CHAN2");
    set("DEC:PROT UART");

    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
