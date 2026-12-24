// Host test of src/decode_scpi.c with scpi.c and the decoders, on a fake deepread.c, scope.c and usb.c:
// command names, reply formats, settings and the screen labels.
#include <stdio.h>
#include <stdlib.h>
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

static bool logging;
bool dlog_app_on(void) { return logging; }
bool scope_relay_pulsing(void) { return false; }
#define LONG_LEN 65536U
static int8_t rec[2][LONG_LEN], buf[DEEP_LEN];
static uint32_t win_len = DEEP_LEN;
static struct scope_info info = {.running = true};
static bool fail_read, tx_busy, was_held;
static unsigned holds, resumes, reads;

int8_t *deep_buffer(void) { return buf; }
int deep_read_at(int ch, int8_t *dst, uint32_t first, unsigned n) {
    reads++;
    if (fail_read || first + n > win_len || n > DEEP_LEN) return -1;
    memcpy(dst, rec[ch - 1] + first, n);
    return (int)n;
}
int deep_read(int ch, int8_t *dst, unsigned n) { return deep_read_at(ch, dst, 0, n); }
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
static unsigned link_polls;
void uart_link_poll(void) { link_polls++; }
static bool interp;
void scope_window(struct scope_window *w) {
    *w = (struct scope_window){.start = 852, .step = 20, .columns = 300, .rate_hz = rate, .len = win_len, .shift = -147,
                               .trig = 3967, .pre = 4031, .post = 4033};
    if (interp) {  // stock's at 20 ns/div: 5 columns a sample, the trigger's 3954.75 at column 148
        w->step = 1, w->rate_hz = 250000000, w->trig = 3954.75;
        w->col16 = 65536 / 5;
        w->start16 = (int64_t)(3954.75 * 65536) - 148 * (int64_t)w->col16;
    }
    if (win_len > DEEP_LEN) {  // ours: 80 values a column
        w->col16 = 5242880U;
        w->start16 = (int64_t)4384 * 65536;
        w->col_s = 80 / (double)rate;
    }
}
void scope_info(struct scope_info *i) { *i = info; }
bool usb_tx_busy(void) { return tx_busy; }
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

// DEC:PROT <p>, the screen's capture, then DEC:DATA:RAW?: the items' text column joined by spaces ("48 69 0A"), "NONE" for none, "error" for NAN
static char dec_text[256], dec_rows[512];
static const char *dec(const char *proto) {
    char line[48];
    snprintf(line, sizeof line, ":DECode:PROTocol %s", proto);
    set(line);
    decode_capture();  // as the scope screen does every DECODE_MS while a protocol is on
    const char *r = q(":DECode:DATA:RAW?");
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

// --- CAN's polarity ------------------------------------------------------------------------------------

static void flip(int ch) {
    for (uint32_t i = 0; i < win_len; i++) rec[ch - 1][i] = (int8_t)(rec[ch - 1][i] == -128 ? 127 : -rec[ch - 1][i]);
}
static void lead(int ch, int part) {  // CH1's trace, dominant low, as CANH (+1) or CANL (-1) of a pair, half as large
    for (uint32_t i = 0; i < win_len; i++) rec[ch - 1][i] = (int8_t)(-part * rec[0][i] / 2);
}
static bool inverted(void) {
    struct decode_status s;
    decode_status(&s);
    const char *r = strrchr(q(":DECode:RESult:RAW?"), ',');
    CHECK(r && !strcmp(r, s.inverted ? ",1" : ",0"));  // the reply's last field
    return s.inverted;
}
static char can_items[sizeof dec_text + sizeof dec_rows];
static const char *can(void) {  // both columns' text of a decode from scratch
    const char *t = dec("CAN");
    snprintf(can_items, sizeof can_items, "%s|%s", t, dec_rows);
    return can_items;
}

// One record both ways round, from both inputs: the same items, and only the other way says so
static void both_ways(const char *what, const char *want, bool diff) {
    char normal[sizeof can_items], shown[sizeof can_items];
    static int8_t keep[LONG_LEN];
    memcpy(keep, rec[0], win_len);
    set(":DECode:CAN:SOURce CHAN1");
    strcpy(normal, can());
    CHECK(!inverted() && strstr(normal, want));
    if (!strstr(normal, want)) printf("  %s: %s\n", what, normal);
    flip(1);
    strcpy(shown, can());
    CHECK(inverted() && !strcmp(shown, normal));
    if (strcmp(shown, normal)) printf("  %s inverted: %s\n", what, shown);
    if (diff) {
        set(":DECode:CAN:SOURce DIFF");
        for (int swapped = 0; swapped < 2; swapped++) {
            memcpy(rec[0], keep, win_len);
            lead(2, swapped ? 1 : -1);
            lead(1, swapped ? -1 : 1);
            strcpy(shown, can());
            CHECK(inverted() == swapped && strstr(shown, want));
            if (!strstr(shown, want)) printf("  %s, leads %d: %s\n", what, swapped, shown);
        }
        set(":DECode:CAN:SOURce CHAN1");
    }
    memcpy(rec[0], keep, win_len);
}

static struct synth yc;
static void can_start(float edge) {
    synth_init(&yc, rec[0], win_len, -60, 60, edge, 3);
    synth_hold(&yc, 1, 200);
}
static void can_end(const char *what, const char *want, bool diff) {
    synth_hold(&yc, 1, (float)win_len);
    both_ways(what, want, diff);
}

static bool flips_after(unsigned captures) {  // running: does one of so many captures come out inverted?
    bool any = false;
    while (captures--) {
        decode_capture();
        any = inverted() || any;
    }
    return any;
}

static void can_polarity(void) {
    static const uint8_t hi[] = {0x48, 0x69}, runs[] = {0x00, 0xFF, 0x00, 0xFF, 0x0F, 0xF0, 0x55, 0xAA};
    static int8_t good[DEEP_LEN];
    win_len = DEEP_LEN;
    rate = 500000;
    info.running = true;
    for (int fixed = 0; fixed < 2; fixed++) {  // Auto finds one rate both ways
        set(fixed ? ":DECode:CAN:BITRate 50000" : ":DECode:CAN:BITRate AUTO");
        can_start(2);
        for (int i = 0; i < 2; i++) synth_can(&yc, 10, 0x123, hi, 2, (struct synth_can_opt){0});
        can_end("classic", "ID123 48 69 CK", true);
        can_start(2);
        synth_can(&yc, 10, 0x1ABCDEF0, runs, 8, (struct synth_can_opt){.ext = true});
        synth_can(&yc, 10, 0x15555555, NULL, 0, (struct synth_can_opt){.ext = true, .rtr = true, .no_ack = true});
        can_end("extended", "ID1ABCDEF0 00 FF 00 FF 0F F0 55 AA CK", true);
        can_start(2);  // one good frame among the errors settles it
        synth_can(&yc, 10, 0x100, runs, 2, (struct synth_can_opt){.no_stuff = true});
        synth_hold(&yc, 1, 200);
        synth_can(&yc, 10, 0x0F0, hi, 2, (struct synth_can_opt){.bad_crc = true});
        synth_can(&yc, 10, 0x123, hi, 1, (struct synth_can_opt){0});
        can_end("errors", "? ID123 48 CK", true);
    }
    set(":DECode:CAN:FD:BITRate 125000");
    can_start(1);
    synth_can_fd(&yc, 10, 4, 0x2A, hi, 2, (struct synth_fd_opt){.brs = true});
    synth_can_fd(&yc, 10, 4, 0x1ABCDEF0, runs, 8, (struct synth_fd_opt){.ext = true});
    can_end("FD", "FD02A 48 69 CK", true);
    set(":DECode:CAN:FD:BITRate 2000000");
    set(":DECode:CAN:BITRate AUTO");

    // Our gateware's long record, in pieces: a frame over a piece's edge, one near the end
    win_len = 65536;
    for (int one = 0; one < 2; one++) {
        can_start(4);
        synth_hold(&yc, 1, 7700);
        synth_can(&yc, 20, 0x123, hi, 2, (struct synth_can_opt){0});
        synth_hold(&yc, 1, 50000);
        synth_can(&yc, 20, 0x7F0, runs, 4, (struct synth_can_opt){0});
        can_end("long", "|7903,8302,123,8224;", false);
        if (one) set(":DECode:CAN:BITRate 25000");
    }
    set(":DECode:CAN:BITRate AUTO");
    for (int swapped = 0; swapped < 2; swapped++) {  // CH1 - CH2, in pieces of half the size
        win_len = 32768;
        set(":DECode:CAN:SOURce DIFF");
        can_start(4);
        synth_hold(&yc, 1, 3800);
        synth_can(&yc, 20, 0x123, hi, 2, (struct synth_can_opt){0});
        synth_hold(&yc, 1, (float)win_len);
        lead(2, swapped ? 1 : -1);
        lead(1, swapped ? -1 : 1);
        CHECK(!strncmp(can(), "ID123 48 69 CK", 14) && inverted() == swapped);
    }
    set(":DECode:CAN:SOURce CHAN1");
    win_len = DEEP_LEN;

    // No good frame: what the input's own way reads stays, wrong CRCs, a frame its record cuts and noise alike
    can_start(2);
    for (int i = 0; i < 3; i++) synth_can(&yc, 10, 0x0F0, hi, 2, (struct synth_can_opt){.bad_crc = true});
    synth_hold(&yc, 1, DEEP_LEN);
    CHECK(strstr(can(), "ID0F0 48 69 CK") && !inverted() && !flips_after(9));
    flip(1);
    dec("CAN");
    CHECK(!inverted() && !flips_after(9));
    uart_record(1, 26, "No CAN here, but 8N1 and long gaps.", 0);
    char uart[sizeof can_items];
    strcpy(uart, can());
    for (int i = 0; i < 2; i++) {
        CHECK(!inverted() && !flips_after(9));
        flip(1);
    }
    CHECK(!strcmp(uart, can()));
    for (unsigned i = 0; i < 400; i++) {  // random frames of UART, either way up: none is a CAN frame by chance
        synth_init(&yc, rec[0], DEEP_LEN, -30, 30, 2, 3);
        yc.seed = i;
        synth_hold(&yc, 1, 300);
        while (yc.t < DEEP_LEN) {
            uint32_t b = synth_rand(&yc);
            synth_uart(&yc, 10, b & 0xFFU, 8, 0, 1);
            if (!(b >> 8 & 7U)) synth_hold(&yc, 1, 120);
        }
        if (i & 1U) flip(1);
        dec("CAN");
        CHECK(!inverted());
    }

    // Running: a line found the other way round stays so through records without a good frame, for 10 s
    can_start(2);
    synth_can(&yc, 10, 0x123, hi, 2, (struct synth_can_opt){0});
    synth_hold(&yc, 1, DEEP_LEN);
    flip(1);
    memcpy(good, rec[0], sizeof good);
    dec("CAN");
    CHECK(inverted());
    can_start(2);
    synth_can(&yc, 10, 0x0F0, hi, 2, (struct synth_can_opt){.bad_crc = true});
    synth_hold(&yc, 1, DEEP_LEN);
    flip(1);
    for (int i = 0; i < 20; i++) {
        CHECK(decode_capture() == 4 && inverted());
    }
    decode_capture();
    CHECK(!inverted());
    // then the other way is looked at one capture in four: found in the fourth at the latest, and in any when stopped
    unsigned waits = 0;
    memcpy(rec[0], good, sizeof good);
    while (decode_capture(), !inverted() && waits < 9) waits++;
    CHECK(waits <= 3);
    flip(1);  // the probe moved to the other wire: at once
    CHECK(decode_capture() == 4 && !inverted());
    uart_record(1, 26, "Something else", 0);
    decode_capture();
    decode_capture();
    memcpy(rec[0], good, sizeof good);
    decode_capture();
    CHECK(!inverted());  // not its turn
    info.running = false;
    decode_capture();
    CHECK(inverted());
    uart_record(1, 26, "Stopped on it", 0);
    CHECK(flips_after(30) && inverted());  // stopped, one record reads one way however long it is looked at
    set(":DECode:CAN:SAMP 75");  // a setting starts afresh
    dec("CAN");
    CHECK(!inverted() && !flips_after(5));
    info.running = true;
}

static void long_uart(int ch, uint32_t len, float spb, const char *text, float at) {
    struct synth y;
    synth_init(&y, rec[ch - 1], len, -30, 30, spb / 4, 3);
    synth_hold(&y, 1, at);
    for (const char *c = text; *c; c++) synth_uart(&y, spb, (uint8_t)*c, 8, 0, 1);
    synth_hold(&y, 1, (float)len);
}

// Our gateware's records past the record buffer, thresholded whole in pieces: frames over the pieces' edges and at the
// record's end, one channel's 65536 (a Single), CH1 - CH2 and I2C on 32768 a channel; at 1 ms/div 230400 baud, which
// 500 kS/s can't give (4 samples a bit). Stopped, a record is decoded once.
static void long_records(void) {
    win_len = 65536;
    rate = 4032258;
    const float spb = 4032258.0f / 230400;
    long_uart(1, win_len, spb, "ACROSS", 8000 - 3 * 10 * spb);
    for (unsigned i = 10000; i < 40000; i++) rec[0][i] = 30;
    long_uart(2, win_len, spb, "END", (float)(win_len - 200) - 3 * 10 * spb);
    set(":DECode:UART:SOURce CHANnel1");
    set(":DECode:UART:BAUD 230400");
    CHECK_STR(dec("UART"), "41 43 52 4F 53 53");
    set(":DECode:UART:SOURce CHANnel2");
    CHECK_STR(dec("UART"), "45 4E 44");
    CHECK(strstr(dec_rows, ",45,") && strtoul(dec_rows, NULL, 10) > 64000);
    set(":DECode:UART:BAUD AUTO");
    long_uart(2, win_len, spb, "Up to the end it goes", 20000);
    dec("UART");
    struct decode_status ds;
    decode_status(&ds);
    CHECK(ds.state == DECODE_OK && ds.baud == 230400 && ds.len == 65536);
    struct dec_label l[4];  // 80 values a column from 4384: the first frame, of 175, at 20000
    CHECK(decode_labels(l, 1) == 1 && l[0].x0 == (20000 - 4384) / 80 && l[0].x1 == (20175 - 4384) / 80);

    char up[10] = "U";  // 2400 baud, 1680 values a bit: detected all the same (stock's record at this timebase: 210)
    long_uart(2, win_len, 4032258.0f / 2400, up, 20000);
    CHECK_STR(dec("UART"), "55");
    decode_status(&ds);
    CHECK(ds.baud == 2400);
    char busy[410];  // a line never idle, 409 frames of 160: the list keeps the 200 from 8 divisions before the middle
    memset(busy, 'a', sizeof busy - 1);
    busy[sizeof busy - 1] = 0;
    long_uart(2, win_len, 16, busy, 40);
    const struct dec_item *it;
    unsigned polls = link_polls;
    set(":DECode:UART:BAUD 252016");
    dec("UART");
    CHECK(link_polls - polls >= 18);  // the bridge's link after each of the 18 pieces
    CHECK(decode_items(&it) == 200 && it[0].end >= 32768 - 400 * 80 / 2 && it[0].start <= 32768 - 400 * 80 / 2);
    set(":DECode:UART:BAUD AUTO");
    long_uart(2, win_len, spb, "Up to the end it goes", 20000);

    unsigned before = reads;  // running, it decodes again; stopped once, until a setting or another stop
    decode_capture();
    CHECK(reads == before + 18);  // 65536 in pieces of 8000, twice
    info.running = false;
    info.stops++;
    decode_capture();
    before = reads;
    CHECK(decode_capture() == 21 && reads == before);
    tx_busy = true;  // a reply going out doesn't take the result off (HDS242S, 2026-12-21: Busy until RUN)
    decode_status(&ds);
    CHECK(decode_capture() == 21 && ds.state == DECODE_OK);
    decode_status(&ds);
    CHECK(ds.state == DECODE_OK);
    unsigned tb = info.timebase;  // zoomed meanwhile: busy, as it has to be decoded anew; zoomed back, the result stands again
    info.timebase = (uint16_t)(tb + 1);
    CHECK(decode_capture() < 0);
    decode_status(&ds);
    CHECK(ds.state == DECODE_BUSY);
    info.timebase = (uint16_t)tb;
    CHECK(decode_capture() == 21 && reads == before);
    tx_busy = false;
    CHECK(decode_capture() == 21 && reads == before);
    decode_status(&ds);
    CHECK(ds.state == DECODE_OK);
    set(":DECode:UART:PARity EVEN");
    decode_capture();
    CHECK(reads > before);
    before = reads;
    info.stops++;
    decode_capture();
    CHECK(reads > before);
    info.running = true;
    set(":DECode:UART:PARity NONE");
    set(":DECode:UART:SOURce CHANnel1");

    win_len = 32768;
    long_uart(1, win_len, 26.0f, "Hi", 29990);
    for (unsigned i = 0; i < win_len; i++) rec[1][i] = (int8_t)-rec[0][i];
    set(":DECode:UART:BAUD 155087");  // 4032258 / 26
    CHECK_STR(dec("RS485"), "48 69");
    set(":DECode:UART:BAUD AUTO");
    synth_init(&ya, rec[0], win_len, -30, 30, 2, 3);  // SCL on CH1, SDA on CH2, the START's frame over 24000
    synth_init(&yb, rec[1], win_len, -20, 35, 2, 3);
    both(1, 1, 23900);
    both(1, 0, 10);
    static const uint8_t bytes[] = {0xA0, 0x12};
    for (unsigned b = 0; b < 2; b++) {
        for (int k = 8; k >= 0; k--) {
            int v = k ? bytes[b] >> (k - 1) & 1 : 0;
            both(0, v, 10);
            both(1, v, 10);
            both(0, v, 5);
        }
    }
    both(0, 0, 5);
    both(1, 0, 5);
    both(1, 1, (float)win_len);
    set(":DECode:I2C:SDA CHANnel2");
    CHECK_STR(dec("I2C"), "S50W+ 12+P");
    set(":DECode:I2C:SDA CHANnel1");
    win_len = DEEP_LEN;
    rate = 500000;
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

// The line as the UART trigger gets it: the format set, the rate set or the one Auto found last, the polarity of each protocol
static bool line_is(int ch, uint32_t baud, unsigned bits, unsigned parity, bool inverted) {
    struct scope_serial_line l;
    decode_serial_line(&l, ch);
    bool ok = l.baud == baud && l.bits == bits && l.parity == parity && l.inverted == inverted;
    if (!ok) printf("line: %lu baud, %u bits, parity %u, inverted %d\n", (unsigned long)l.baud, l.bits, l.parity, l.inverted);
    return ok;
}

static void test_line(void) {
    decode_defaults();
    CHECK(line_is(1, 0, 8, 0, false));
    uart_record(1, 500000.0f / 9600, "\xCC\xCC", 0);  // its shortest pulse is two bits: a slower rate, until a record says better
    dec("UART");
    struct scope_serial_line slow;
    decode_serial_line(&slow, 1);
    CHECK(slow.baud > 3000 && slow.baud < 5000);
    uart_record(1, 500000.0f / 9600, "Hi!\n", 0);
    dec("UART");
    CHECK(line_is(1, 9600, 8, 0, false));
    uart_record(1, 500000.0f / 9600, "\xCC\xCC", 0);  // and not back
    dec("UART");
    CHECK(line_is(1, 9600, 8, 0, false));
    uart_record(1, 500000.0f / 19200, "Hello", 0);  // another line
    dec("UART");
    CHECK(line_is(1, 19200, 8, 0, false));
    set(":DECode:UART:BAUD 57600;:DEC:UART:BITS 7;:DEC:UART:PAR ODD;:DEC:UART:POL INV");
    CHECK(line_is(1, 57600, 7, 1, true));
    set(":DEC:UART:PAR EVEN;:DEC:PROT LIN");
    CHECK(line_is(1, 57600, 8, 0, false));
    set(":DEC:UART:POL NORM;:DEC:PROT RS232");
    CHECK(line_is(1, 57600, 7, 2, true));
    set(":DEC:PROT RS485");  // CH1 - CH2: CH2 is the inverse
    CHECK(line_is(1, 57600, 7, 2, false) && line_is(2, 57600, 7, 2, true));
    set(":DEC:RS485:POL INV");
    CHECK(line_is(1, 57600, 7, 2, true) && line_is(2, 57600, 7, 2, false));
    set(":DEC:RS485:SOUR CHAN2");
    CHECK(line_is(1, 57600, 7, 2, true) && line_is(2, 57600, 7, 2, true));
    set(":DEC:PROT OFF;:DEC:UART:BAUD AUTO");  // chosen anew: the rate found before is forgotten
    CHECK(line_is(2, 0, 7, 2, false));
    set(":DEC:UART:BAUD 57600");
    decode_defaults();
    CHECK(line_is(1, 0, 7, 2, false));
}

// The rate Auto keeps for the UART trigger: two pulses of noise don't move it, also where no frame is read (less than a
// frame of idle before them); a faster line does, from its first record
static void auto_rate_kept(void) {
    static const char *const texts[] = {"UUUU", "OK\r\n", "Hello", "\xff\xff", "UART-k", "a"};
    uint32_t was_rate = rate, was_len = win_len;
    rate = 500000, win_len = 8000;
    set(":DEC:PROT UART;:DEC:UART:SOUR CHAN1;:DEC:UART:POL NORM;:DEC:UART:PAR NONE;:DEC:UART:BITS 8");
    for (unsigned t = 0; t < sizeof texts / sizeof texts[0]; t++) {
        for (unsigned w = 4; w <= 26 * 2; w += 11) {
            float at = w & 1 ? 500 : 900;
            set(":DEC:UART:BAUD AUTO");
            long_uart(1, win_len, 500000.0f / 9600, "Known", 500);
            decode_capture();
            CHECK(line_is(1, 9600, 8, 0, false));
            long_uart(1, win_len, 500000.0f / 9600, texts[t], at);
            for (unsigned i = 0; i < w; i++) rec[0][5000 + i] = rec[0][6500 + i] = -30;
            decode_capture();
            CHECK(line_is(1, 9600, 8, 0, false));
        }
    }
    for (unsigned r = 0; r < 3; r++) {
        static const uint32_t faster[] = {19200, 38400, 115200};
        struct synth y;
        set(":DEC:UART:BAUD AUTO");
        long_uart(1, win_len, 500000.0f / 9600, "Known", 500);
        decode_capture();
        float spb = 500000.0f / (float)faster[r];
        synth_init(&y, rec[0], win_len, -30, 30, 1, 2);
        synth_hold(&y, 1, 300);
        for (const char *c = "UART-k"; *c; c++) synth_uart(&y, spb, (uint8_t)*c, 8, 0, 1), synth_hold(&y, 1, 20 * spb);
        synth_hold(&y, 1, (float)win_len);
        decode_capture();
        CHECK(line_is(1, faster[r], 8, 0, false));
    }
    set(":DEC:UART:BAUD AUTO");
    rate = was_rate, win_len = was_len;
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
    CHECK_Q(":DECode:RESult:RAW?", "OK,UART,4,500000,9600,-33,33,0,0,0,0");
    CHECK_Q(":DECode:UART:FORMat?", "HEX");  // the strip's characters: the result and its text stay
    set(":DEC:UART:FORM ASC");
    CHECK_Q(":DECode:UART:FORMat?", "ASC");
    CHECK_Q(":DECode:RESult:RAW?", "OK,UART,4,500000,9600,-33,33,0,0,0,0");
    CHECK_STR(dec("UART"), "H i ! LF");  // here FORMat is Show as's HEX and ASCii
    q(":DECode:UART:FORMat 8N1");
    CHECK(scpi_error_pop() == SCPI_ERR_ILLEGAL_VALUE);
    set(":DEC:UART:FORM HEX");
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
    q(":DECode:DATA:RAW?");
    CHECK(scpi_error_pop() == -221);
    set(":DECode:STATe ON");  // the protocol it had
    CHECK_Q(":DECode:PROTocol?", "UART");
    CHECK_Q(":DECode:DATA:RAW?", "NAN");  // a setting changed: no result until the next decode
    CHECK(scpi_error_pop() == -230);
    CHECK_Q(":DECode:RESult:RAW?", "NONE,UART,4,500000,9600,-33,33,0,0,0,0");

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
    CHECK_Q(":DECode:RESult:RAW?", "SLOW,UART,0,500000,200000,-33,33,0,0,0,0");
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
    CHECK_Q(":DECode:RESult:RAW?", "OK,RS232,1,500000,19200,-33,33,0,0,0,0");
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
    CHECK_Q(":DECode:RESult:RAW?", "OK,RS485,2,500000,19200,-33,33,0,0,0,0");
    chans[1].rec_range = 7, chans[1].rec_pos = 12;  // CH2 at 2 V/div, 12 counts up: half the counts, shifted
    for (unsigned i = 0; i < DEEP_LEN; i++) rec[1][i] = (int8_t)(-rec[0][i] / 2 + 12);
    CHECK_STR(dec("RS485"), "48 69");
    chans[1].rec_range = 6, chans[1].rec_pos = 0;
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
    CHECK_Q(":DECode:RESult:RAW?", "OK,LIN,4,500000,19200,-33,33,0,0,0,0");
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
    CHECK_Q(":DECode:RESult:RAW?", "OK,CAN,14,500000,50000,-33,33,0,0,0,0");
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
    can_polarity();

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
    CHECK_Q(":DECode:RESult:RAW?", "OK,MODBUS,7,500000,19200,-33,33,0,0,0,0");
    {   // OpenOSC's replies, as its panel takes them: 18 fields, the CSV by column name
        char a[200], b[200];
        snprintf(a, sizeof a, "%s", q(":DECode:RESult?"));
        unsigned commas = 0;
        for (const char *c = a; *c; c++) commas += *c == ',';
        CHECK(commas == 17 && !strncmp(a, "done,MODBUS,1,0,0,0,0,8000,8000,", 32) && strstr(a, ",500000,1,"));
        const char *d = q(":DECode:DATA?");
        CHECK(d[0] == '#' && strstr(d, "start_s,kind,flags,id_hex,data_hex,crc_state,crc_received\r\n") &&
              strstr(d, ",modbus_frame,,11,03 00 6B 00 03,ok,8776\r\n"));
        tx_busy = true;  // a try while a reply goes out: the last result stands
        decode_capture();
        tx_busy = false;
        snprintf(b, sizeof b, "%s", q(":DECode:RESult?"));
        CHECK_STR(b, a);
        dec("MODBUS");
        CHECK(strcmp(q(":DECode:RESult?"), a));  // a new decode: a new revision
        set(":DECode:UART:PARity EVEN");
        CHECK_Q(":DECode:RESult?", "NAN");
        CHECK(scpi_error_pop() == -230);
        set(":DECode:UART:PARity NONE");
        dec("MODBUS");
    }
    CHECK(decode_rx());
    // the decode log's tap: one call a successful capture, with the frame's items and the stamps of the read
    decode_set_tap(on_tap);
    CHECK_STR(dec("MODBUS"), "A11 F03 00 6B 00 03 CK8776");
    CHECK(taps == 1 && last_tap.proto == DECODE_MODBUS && last_tap.n == 7 && last_tap.raw == 8 && last_tap.samples == 8000 &&
          last_tap.baud == 19200 && last_tap.ready_us == 41000 && last_tap.start_us == 1000 && last_tap.running &&
          last_tap.fmt.bits == 8 && last_tap.rate_hz == 500000.0 && (tap_items[6].flags & DEC_F_STOP));
    info.running = false;
    CHECK_STR(dec("MODBUS"), "A11 F03 00 6B 00 03 CK8776");
    CHECK(taps == 2 && !last_tap.running);  // a stopped scope decodes the same record again: the tap is told
    info.running = true;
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
    CHECK_Q(":DECode:RESult:RAW?", "OK,ONEWIRE,4,500000,0,-33,33,0,0,0,0");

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
    CHECK_Q(":DECode:RESult:RAW?", "OK,IR,6,50000,0,-33,33,0,0,0,0");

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
    CHECK_Q(":DECode:RESult:RAW?", "OK,WS2812,2,20000000,0,-33,33,0,0,0,0");

#ifdef BOARD_HDS242S_V12
    // V12: a record over 350 ms (8000 samples at 10 kSa/s: 0.8 s, 50 ms/div) is too slow without a read, as the read
    // would hold the scope that long; 20 ms/div's 320 ms still reads
    rate = 10000;
    unsigned was = reads;
    CHECK_STR(dec("IR"), "NONE");
    CHECK(reads == was);
    CHECK_Q(":DECode:RESult:RAW?", "SLOW,IR,0,10000,0,0,0,0,0,0,0");
    rate = 25000;
    dec("IR");
    CHECK(reads > was);
#endif
    rate = 500000;

    // The strip's labels: DEC:DATA:RAW?'s text without marks (errors are drawn red), I2C without S, ACK and P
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
        decode_set_radix(DECODE_ASCII);  // UART's bytes as characters; none visible, or another protocol's: hex
        static const struct { uint32_t v; enum decode_proto p; const char *want; } as[] = {
            {0x48, DECODE_UART, "H"}, {0x21, DECODE_RS232, "!"}, {0x7E, DECODE_RS485, "~"}, {0x20, DECODE_UART, "SP"},
            {0x0D, DECODE_UART, "CR"}, {0x7F, DECODE_UART, "7F"}, {0xC8, DECODE_UART, "C8"}, {0x48, DECODE_SPI, "48"},
            {0x48, DECODE_LIN, "48"}, {0x48, DECODE_MODBUS, "48"}};
        for (size_t i = 0; i < sizeof as / sizeof as[0]; i++) {
            lab = (struct dec_label){.value = as[i].v};
            decode_label_text(t, sizeof t, &lab, as[i].p);
            CHECK_STR(t, as[i].want);
        }
        decode_set_radix(DECODE_HEX);
    }

    // No signal, read failure, busy
    memset(rec[0], 3, DEEP_LEN);
    CHECK_STR(dec("UART"), "NONE");
    CHECK_Q(":DECode:RESult:RAW?", "NOSIGNAL,UART,0,500000,0,3,3,0,0,0,0");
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
    CHECK_Q(":DECode:RESult:RAW?", "OK,MDIO,6,500000,0,-42,42,-42,42,0,0");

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

    // 20 ns/div under stock's gateware: a frame of 9.5 bits of 5 samples from the trigger's sample on, 5 columns each
    interp = true;
    struct synth y;
    synth_init(&y, rec[0], DEEP_LEN, -30, 30, 1, 0);
    synth_hold(&y, 1, 3955);
    synth_uart(&y, 5, 0x55, 8, 0, 1);
    synth_hold(&y, 1, DEEP_LEN);
    set(":DECode:UART:BAUD AUTO");  // found: past what a set baud may be
    CHECK(decode_capture() == 1 && decode_labels(l, 4) == 1);
    CHECK(abs((int)l[0].x0 - 149) <= 5 && l[0].cut_right && l[0].x1 == 299);  // to column 149 + 237
    synth_init(&y, rec[0], DEEP_LEN, -30, 30, 1, 0);
    synth_hold(&y, 1, 3930);  // 25 samples earlier: whole on the screen
    synth_uart(&y, 5, 0x55, 8, 0, 1);
    synth_hold(&y, 1, DEEP_LEN);
    CHECK(decode_capture() == 1 && decode_labels(l, 4) == 1 && !l[0].cut_left && !l[0].cut_right);
    CHECK(abs((int)l[0].x0 - 24) <= 5 && abs((int)l[0].x1 - l[0].x0 - 238) <= 13);
    printf("20 ns/div: columns %d-%d\n", l[0].x0, l[0].x1);
    interp = false;

    long_records();
    auto_rate_kept();

    // Gate closed (the meter screen holds the buffer): no read, decode or list touches it
    decode_scpi_gate(gate_closed);
    unsigned before = reads;
    buf[0] = 42;
    CHECK_STR(dec("UART"), "error");
    CHECK(scpi_error_pop() == -230);
    CHECK(decode_capture() < 0 && reads == before && buf[0] == 42);
    decode_scpi_gate(NULL);
    CHECK_Q(":DECode:PROTocol?", "UART");  // settings still answer

    // OpenOSC's protocols we have not built (MAVLINK, SBUS, CRSF, DSHOT since OpenOSC b71adb15, CJTAG and I3C since
    // OpenOSC f05af46a): -224, the protocol stays
    static const char *const unbuilt[] = {"MAVLINK", "SBUS", "CRSF", "DSHOT", "DMX512", "CJTAG", "I3C"};
    for (unsigned i = 0; i < sizeof unbuilt / sizeof unbuilt[0]; i++) {
        char line[48];
        snprintf(line, sizeof line, ":DECode:PROTocol %s", unbuilt[i]);
        q(line);
        CHECK(scpi_error_pop() == -224);
        CHECK_Q(":DECode:PROTocol?", "UART");
    }
    q(":DECode:CRSF:BAUD 420000");  // OpenOSC 003eec10's CRSF rate: no CRSF decoder here, so no node
    CHECK(scpi_error_pop() == -113);

    test_line();
    rate = 192000;
    info.running = false;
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
    info.running = true;
    CHECK(au_start(true));
    for (unsigned i = 0; i < 500; i++) au_poll(i);
    CHECK(au_status()->state == AU_READY && au_status()->records == 3);
    dinfo.reads++;
    CHECK(!au_apply(4, 1) && au_status()->state == AU_ERROR);

    info.running = false;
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
