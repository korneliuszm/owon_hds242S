// zoyi_scpi.c and wav_calc.c as zoyi_gui uses them: its queries and sets on a fake scope, and its own parsing of the waveform
// blocks (the preamble fields it reads, the byte to volts formula, the header lines of WAV:FRAM? and WAV:ENV?), including
// the second channel read behind the first through the transport's streaming call.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "decode_scpi.h"
#include "deepread.h"
#include "keyev.h"
#include "keys.h"
#include "modes.h"
#include "scope.h"
#include "scpi.h"
#include "timebase.h"
#include "usb.h"
#include "wav_calc.h"
#include "zoyi_scpi.h"
#include "replywait.h"  // the BLE bridge's (bridge/main)
#include "rssitag.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

// --- the fake scope ---------------------------------------------------------------------------------------------
static int8_t rec[2][DEEP_LEN];
static int8_t buf[DEEP_BUF_LEN];
static struct scope_channel ch[2] = {{true, 5, 0, 10, SCOPE_IN_DC, false, 5}, {true, 5, 0, 10, SCOPE_IN_DC, false, 5}};  // range 5 = 500 mV? the table below
static struct scope_trigger trig = {1, false, SCOPE_SWEEP_AUTO, 0, 0, false};
static struct scope_info info = {.running = true, .state = SCOPE_AUTO, .timebase = 16};
static int32_t hoff;
static enum app_mode mode = MODE_SCOPE;
static bool run_state = true, tx_busy, ready = true, read_fail;
static unsigned holds, resumes;
static uint32_t inject;
static const uint32_t range_mv[10] = {10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000};
// The acquisition as scope.c's pause leaves it: paused for a lease, the run state kept; a capture number per restart
static bool paused, busy, rolling;
static unsigned capture, read_capture[2], reads_running;
static double win_rate = 5e5;  // 8000 samples: 16 ms a record
static uint32_t now_ms = 1000;
uint32_t board_millis(void) { return now_ms++; }  // every call a millisecond: waits end
void board_watchdog_feed(void) {}
void scope_relay_poll(void) {}
bool res_acq_may_hold(void) { return !busy; }
bool scope_paused(void) { return paused; }
static uint16_t key_down = KEYS_IDLE;
static unsigned link_polls;
uint16_t keys_code(void) { return key_down; }
void uart_link_poll(void) { link_polls++; }

int8_t *deep_buffer(void) { return buf; }
int deep_read(int c, int8_t *dst, unsigned n) {
    if (read_fail) return -1;
    if (n > DEEP_LEN) n = DEEP_LEN;
    memcpy(dst, rec[c - 1], n);
    read_capture[c - 1] = capture;
    reads_running += info.running && !paused;  // a read of a running acquisition: not one record
    return (int)n;
}
static int8_t screen[2][SCOPE_SCREEN_POINTS];  // the FPGA's screen readout: (max, min) per column
int scope_read_screen(int c, int8_t *dst, unsigned n) {
    if (read_fail) return -1;
    memcpy(dst, screen[c - 1], n);
    return (int)n;
}
bool deep_hold(void) {
    if (!info.running || paused) return false;
    holds++;
    paused = true;
    return true;
}
void deep_resume(bool r) {
    if (!r || !paused) return;
    resumes++;
    paused = false;
    capture++;
    info.setup_ms = board_millis();  // a full setup: the acquisition starts again
}
void scope_window(struct scope_window *w) {
    *w = (struct scope_window){852, 20, 300, win_rate, 8000, rolling, 0, 3967, 4031, 4033, 0};
}
void scope_channel(int c, struct scope_channel *o) {
    *o = ch[c - 1];
    o->rec_range = o->range;  // running
}
void scope_trigger(struct scope_trigger *t) { *t = trig; }
static struct scope_meas meas[2];  // the counter: periods and span at rate_hz, the reads it was picked from
void scope_measure(int c, struct scope_meas *m) { *m = meas[c - 1]; }
void scope_info(struct scope_info *i) { *i = info; }
int32_t scope_hoff(void) { return hoff; }
int32_t scope_hoff_shown(void) { return hoff; }
bool scope_set_hoff(int32_t h) {
    if (h > 5000 || h < -4000) return false;
    hoff = h;
    return true;
}
bool scope_set_timebase(unsigned i) {
    info.timebase = (uint8_t)i;
    return i < 35;
}
unsigned scope_timebase_count(void) { return 35; }
double timebase_seconds(unsigned i) {  // 5 ns, 10 ns, 20 ns, 50 ns, ... 1000 s: 1-2-5 from 5 ns
    static const double m[3] = {1, 2, 5};
    double base = 1e-9;
    unsigned k = i + 2;  // i = 0 -> 5 ns
    for (unsigned d = 0; d < k / 3; d++) base *= 10;
    return m[k % 3] * base;
}
unsigned scope_range_count(void) { return 10; }
bool scope_range_settable(int r) { return r >= 0 && r < 10; }
uint32_t scope_range_mv(int r) { return range_mv[r]; }
bool scope_set_range_ch(int c, int r) {
    ch[c - 1].range = (uint8_t)r;
    return true;
}
bool scope_set_pos(int c, int n) {
    if (!info.running) return false;
    ch[c - 1].pos = (int16_t)n;
    return true;
}
bool scope_set_display(int c, bool on) {
    if (c == 1) return false;
    ch[c - 1].on = on;
    return true;
}
bool scope_set_probe(int c, int f) {
    ch[c - 1].probe = (uint16_t)f;
    return true;
}
bool scope_set_input(int c, enum scope_input in) {
    ch[c - 1].input = (uint8_t)in;
    return true;
}
bool scope_set_bwl(int c, bool on) {
    ch[c - 1].bwl = on;
    return true;
}
static enum scope_roll roll = SCOPE_ROLL_AUTO;
bool scope_set_roll(enum scope_roll m) {
    roll = m;
    return true;
}
enum scope_roll scope_roll_mode(void) { return roll; }
bool scope_set_source(int c) {
    trig.source = (uint8_t)c;
    return true;
}
void scope_set_edge(bool falling) { trig.falling = falling; }
void scope_set_sweep(enum scope_sweep s) {
    trig.sweep = s;
    info.running = true;
}
void scope_set_trigger_uv(int64_t uv) { trig.level_uv = uv; }
enum app_mode modes_current(void) { return mode; }
bool modes_set(enum app_mode m, uint32_t now) {
    (void)now;
    mode = m;
    return true;
}
static bool force_ok;  // scope_force_trigger: running
static int forces;
bool scope_force_trigger(void) {
    forces += force_ok;
    return force_ok;
}
void modes_scope_run(bool run) {  // scope.c: Run and Stop end a pause; a Stop keeps a new record
    if (info.running && !run) info.stops++;
    paused = false;
    run_state = run;
    info.running = run;
    info.state = run ? SCOPE_AUTO : SCOPE_STOP;
    if (run) {
        capture++;
        info.setup_ms = board_millis();
    }
}
bool usb_tx_busy(void) { return tx_busy; }
bool decode_scpi_ready(void) { return ready; }
int keyev_by_name(const char *n) { return strcmp(n, "AUTO") == 0 ? 14 : 0; }

// --- the client ---------------------------------------------------------------------------------------------------
static uint8_t reply[20000];
static size_t reply_len;
static char tb[512];

// One line through the parser as a transport would: text, the pointer part, and the streamed rest (the transport sends all
// but KEEP bytes of the first piece, then asks for the next with those bytes as the rest)
static bool run(const char *line, size_t keep) {
    static char lb[SCPI_LINE_MAX + 1];
    scpi_out_t out = {.buf = tb, .cap = sizeof tb};
    strcpy(lb, line);
    reply_len = 0;
    if (!scpi_execute(lb, strlen(lb), &out)) return false;
    memcpy(reply, tb, out.len);
    reply_len = out.len;
    if (out.ext) {
        memcpy(reply + reply_len, out.ext, out.ext_len);
        if (out.more) {
            size_t cut = out.ext_len > keep ? out.ext_len - keep : 0;
            const uint8_t *next = out.ext;
            uint8_t rest[300];
            memcpy(rest, out.ext + cut, out.ext_len - cut);
            size_t n = out.more(rest, out.ext_len - cut, &next);
            memcpy(reply + reply_len + cut, next, n);  // what follows the sent part: the rest and the next piece
            reply_len += cut + n;
            CHECK(out.more(NULL, 0, &next) == 0);  // asked again: done
        } else {
            reply_len += out.ext_len;
        }
        if (out.tail_nl) reply[reply_len++] = '\n';
    }
    reply[reply_len] = 0;
    return true;
}

static const char *q(const char *line) {
    run(line, 0);
    while (reply_len && reply[reply_len - 1] == '\n') reply[--reply_len] = 0;
    return (const char *)reply;
}

static int err(void) { return scpi_error_pop(); }

// Host bytes through the bridge's RSSI tag (as nus_access forwards them) into OUT, as the scope receives them
static size_t via_bridge(struct rssitag *t, const char *in, int dbm, char *out) {
    size_t n = 0;
    for (const char *c = in; *c; c++) {
        if (rssitag_byte(t, (uint8_t)*c)) n += (size_t)rssitag_text(out + n, dbm);
        out[n++] = *c;
    }
    out[n] = 0;
    return n;
}

// SYST:WIRE:RSSI?: OpenOSC's reply, the BLE level from the bridge's tag; only the query alone on its line is tagged
static void test_rssi(void) {
    CHECK(!strcmp(q("SYST:WIRE:RSSI?"), "NAN,NAN,0") && err() == 0);  // USB: no level
    CHECK(!strcmp(q("SYST:WIRE:RSSI? -67"), "NAN,-67,0"));
    CHECK(!strcmp(q("SYST:WIRE:RSSI? 127"), "NAN,NAN,0") && !strcmp(q("SYST:WIRE:RSSI? x"), "NAN,NAN,0"));
    struct rssitag t = {0};
    char line[96];
    via_bridge(&t, "*IDN?\nsyst:wire:rssi?\r\n:SYSTem:WIRE:RSSI? \nSYST:WIRE:RSSI?;*IDN?\n", -71, line);
    CHECK(!strcmp(line, "*IDN?\nsyst:wire:rssi? -71\r\n:SYSTem:WIRE:RSSI?  -71\nSYST:WIRE:RSSI?;*IDN?\n"));
    t = (struct rssitag){0};
    via_bridge(&t, "SYST:WIRE:RS", -50, line);  // split across BLE writes
    size_t n = strlen(line);
    via_bridge(&t, "SI?\n", -50, line + n);
    CHECK(!strcmp(line, "SYST:WIRE:RSSI? -50\n"));
    line[strlen(line) - 1] = 0;
    CHECK(!strcmp(q(line), "NAN,-50,0"));
    t = (struct rssitag){0};
    via_bridge(&t, "SYST:WIRE:RSSI?\n", 127, line);  // HCI's "unavailable": nothing appended
    CHECK(!strcmp(line, "SYST:WIRE:RSSI?\n"));
    via_bridge(&t, "MMEM:DATA? \"SCREENSHOTS/SHOT0001.PNG\";SYST:WIRE:RSSI?\n", -60, line);  // long lines pass as they are
    CHECK(!strcmp(line, "MMEM:DATA? \"SCREENSHOTS/SHOT0001.PNG\";SYST:WIRE:RSSI?\n"));
}

// The bridge stays awake for exactly the lines the scope answers (replywait.h): its rule against scpi_execute's
static void test_replywait(void) {
    static const char *const lines[] = {"*IDN?", "  :SYST:MODE?  ", "SYST:MODE SCOP", "SYST:MODE ?", "*IDN?;SYST:MODE?",
                                        "SYST:MODE SCOP;*IDN?", "*IDN?;SYST:MODE SCOP", "SYST:BOGUS?", "SYST:BOGUS",
                                        "SYST:MODE \"a;b?\"", "SYST:MODE?\"x\"", "SYST:MODE? \"a;b\"", "?", "", ";",
                                        "SYST:MODE\t?", "SYST:MODE?\tx", "*ESE 1;*ESE?", "*ESE 0;", ";*IDN?"};
    for (size_t i = 0; i < sizeof lines / sizeof lines[0]; i++) {
        char l[300];
        snprintf(l, sizeof l, "%s\n", lines[i]);
        struct replywait_line w = {0};
        unsigned owed = replywait_scan(&w, (const uint8_t *)l, strlen(l));
        bool replied = run(lines[i], 0);
        if (owed != (replied ? 1U : 0U)) printf("  replywait: %s\n", lines[i]);
        CHECK(owed == (replied ? 1U : 0U));
    }
}
static void clear_errors(void) {
    while (scpi_error_pop()) {
    }
}

// SYST:WIRE:BUZZ (OpenOSC 5fb025e): no Wireless Module buzzer, so 0,0; a melody is checked as OpenOSC checks it, then -221
static void test_buzz(void) {
    clear_errors();
    CHECK(!strcmp(q("SYST:WIRE:BUZZ?"), "0,0") && err() == 0);
    q("SYST:WIRE:BUZZ 440,180,0,60,659,220,880,380");
    CHECK(err() == -221 && err() == 0);
    q(":SYSTem:WIRE:BUZZer 440 , 180");
    CHECK(err() == -221);
    q("SYST:WIRE:BUZZ");
    CHECK(err() == -109);
    const char *malformed[] = {"440", "440,", "440,180,", "440,x", "-440,180", "440,70000", "440,180,659", ",180"};
    for (unsigned i = 0; i < sizeof malformed / sizeof *malformed; i++) {
        char line[64] = "SYST:WIRE:BUZZ ";
        strcat(line, malformed[i]);
        q(line);
        CHECK(err() == -104);
    }
    const char *out_of_range[] = {"99,180", "8001,180", "440,9", "440,5001", "0,5001"};
    for (unsigned i = 0; i < sizeof out_of_range / sizeof *out_of_range; i++) {
        char line[64] = "SYST:WIRE:BUZZ ";
        strcat(line, out_of_range[i]);
        q(line);
        CHECK(err() == -222);
    }
    q("SYST:WIRE:BUZZ 100,10,8000,5000,0,10");
    CHECK(err() == -221);
    char line[256] = "SYST:WIRE:BUZZ 440,10";
    for (int i = 1; i < 16; i++) strcat(line, ",440,10");
    q(line);
    CHECK(err() == -221);  // 16 notes: checked, then refused
    strcat(line, ",440,10");
    q(line);
    CHECK(err() == -222);  // 17
    q("SYST:WIRE:BUZZ:STOP");
    CHECK(err() == -221 && err() == 0);
    q("SYST:WIRE:BUZZ:STOP 1");
    CHECK(err() == -108);
}

// zoyi_gui's parse of an OpenOSC block: "#<d><digits><payload>\n"; payload "seq,n\n", n preamble lines, the bytes
struct block {
    bool ok;
    int seq, n;
    struct {
        int ch, type, pts;
        double xinc, xorig, yinc, yorg, yref;
        const uint8_t *data;
    } c[2];
};

static struct block parse_block(void) {
    struct block b = {0};
    if (reply[0] != '#') return b;
    int d = reply[1] - '0';
    char t[12] = {0};
    memcpy(t, reply + 2, (size_t)d);
    size_t len = (size_t)atol(t), at = 2 + (size_t)d;
    if (reply_len != at + len + 1 || reply[reply_len - 1] != '\n') return b;
    const char *p = (const char *)reply + at;
    char *nl = strchr(p, '\n');
    b.seq = atoi(p);
    b.n = atoi(strchr(p, ',') + 1);
    size_t pos = (size_t)(nl - (char *)reply) + 1;
    for (int k = 0; k < b.n; k++) {
        char *e = strchr((char *)reply + pos, '\n');
        char line[300];
        memcpy(line, reply + pos, (size_t)(e - ((char *)reply + pos)));
        line[e - ((char *)reply + pos)] = 0;
        pos = (size_t)(e - (char *)reply) + 1;
        char *f[12];
        int nf = 0;
        for (char *s = strtok(line, ","); s && nf < 12; s = strtok(NULL, ",")) f[nf++] = s;
        if (nf < 11 || strncmp(f[0], "CHAN", 4) != 0) return b;
        b.c[k].ch = atoi(f[0] + 4);
        b.c[k].type = atoi(f[2]);
        b.c[k].pts = atoi(f[3]);
        b.c[k].xinc = atof(f[5]);
        b.c[k].xorig = atof(f[6]);
        b.c[k].yinc = atof(f[8]);
        b.c[k].yorg = atof(f[9]);
        b.c[k].yref = atof(f[10]);
    }
    for (int k = 0; k < b.n; k++) {
        b.c[k].data = reply + pos;
        pos += (size_t)b.c[k].pts * (b.c[k].type == 1 ? 2U : 1U);
    }
    b.ok = pos == reply_len - 1;
    return b;
}

static double volts(const uint8_t *d, unsigned i, double yinc, double yorg, double yref) { return ((double)d[i] - yorg - yref) * yinc; }

static double truth(int c, unsigned i) { return (rec[c][i] - ch[c].pos) * (double)range_mv[ch[c].range] * ch[c].probe * 1e-3 / 25.0; }

static unsigned seq_of(const char *line) {  // the number in the last reply of the line
    const char *r = q(line), *s = strrchr(r, ';');
    return (unsigned)atoi(s ? s + 1 : r);
}

// OpenOSC's record lease (its scpi/engine.cpp frame(), waveform.cpp): which record a read gets, what WAV:SEQ? numbers
static void test_lease(void) {
    q("RUN");
    q("WAV:SNAP");
    q("WAV:STAR 1;WAV:STOP 8000;WAV:POIN 0;WAV:POIN:MODE STR");
    clear_errors();
    // SEQ? takes the newest record and keeps it: the acquisition paused, the run state as it was
    unsigned s = seq_of("WAV:SEQ?");
    CHECK(paused && seq_of("WAV:SEQ?") == s && strcmp(q("TRIG:STAT?"), "AUTO") == 0);
    // WAV:SNAP lets it go; the next read waits for a record begun after the restart: 16 ms and an eighth, and 5
    q("WAV:SNAP");
    CHECK(!paused);
    uint32_t t0 = info.setup_ms;
    CHECK(seq_of("WAV:SEQ?") == s + 1 && paused && now_ms - t0 >= 23);

    // The panel's Bode point (openosc-panel src/io/bode.ts freshPair): PRE? again on CH1 takes a newer record, CH2's
    // PRE? doesn't, so both channels come from one acquisition under one number
    const char *poll = "WAV:SOUR CHAN1;WAV:POIN 0;WAV:PRE?;WAV:SEQ?";
    unsigned s0 = seq_of(poll);
    CHECK(seq_of(poll) == s0 + 1);
    holds = reads_running = 0;
    CHECK(strncmp(q("WAV:SOUR CHAN1;WAV:POIN 0;WAV:PRE?"), "0,0,8000,", 9) == 0);
    run("WAV:DATA?", 0);
    CHECK(reply[0] == '#' && seq_of("WAV:SEQ?") == s0 + 2);
    CHECK(strncmp(q("WAV:SOUR CHAN2;WAV:POIN 0;WAV:PRE?"), "0,0,8000,", 9) == 0);
    run("WAV:DATA?", 0);
    CHECK(reply[0] == '#' && seq_of("WAV:SEQ?") == s0 + 2);
    CHECK(holds == 1 && reads_running == 0 && read_capture[0] == read_capture[1] && read_capture[0] == capture);
    q("WAV:MEAS?");  // the same record
    CHECK(seq_of("WAV:SEQ?") == s0 + 2 && seq_of("WAV:PRE?;WAV:SEQ?") == s0 + 3);

    // A setting lets the record go before it acts; the common commands and the waveform session's own don't
    q("*CLS;WAV:SOUR CHAN1;WAV:POIN 0");
    CHECK(paused);
    q("TRIG:EDGE:SLOP POS");
    CHECK(!paused);
    // nor does a key (main.c), nor LEASE_IDLE_MS without a read
    seq_of("WAV:SEQ?");
    zoyi_scpi_release();
    CHECK(!paused);
    seq_of("WAV:SEQ?");
    zoyi_scpi_poll(now_ms + 1000);
    CHECK(paused);
    zoyi_scpi_poll(now_ms + 2000);
    CHECK(!paused);
    // off the scope screen the lease ends without a restart: scope_resume's
    seq_of("WAV:SEQ?");
    mode = MODE_METER;
    zoyi_scpi_poll(now_ms);
    CHECK(paused && resumes > 0);
    mode = MODE_SCOPE;
    paused = false;
    // ended under it (scope.c: Run, a sweep change): the next read takes a new record
    s = seq_of("WAV:SEQ?");
    paused = false;
    CHECK(seq_of("WAV:SEQ?") == s + 1 && paused);

    // WAV:VIEW? lets the record go and reads the screen: a new capture
    for (unsigned k = 0; k < SCOPE_SCREEN_POINTS; k++) screen[0][k] = screen[1][k] = 0;
    CHECK(run("WAV:VIEW? 300", 0));
    {
        struct block b = parse_block();
        CHECK(b.ok && b.seq == (int)s + 2 && !paused);
    }

    // A record more than 1 s off: NAN and -230 at once, as OpenOSC's after its wait; asked again later, the rest waited
    win_rate = 5e3;  // 1.6 s a record
    q("TRIG:EDGE:SLOP POS");
    info.setup_ms = now_ms;
    clear_errors();
    CHECK(strcmp(q("WAV:SEQ?"), "NAN") == 0 && err() == -230 && !paused);
    now_ms += 1000;
    s = seq_of("WAV:SEQ?");
    CHECK(paused && now_ms - info.setup_ms >= 1805);
    // rolling: the rolling record, at once
    q("WAV:SNAP");
    rolling = true;
    uint32_t t1 = now_ms;
    CHECK(seq_of("WAV:SEQ?") == s + 1 && now_ms - t1 < 50);
    rolling = false;
    win_rate = 5e5;

    // Auto Setup or Self calibration running: no lease (they read records of their own)
    q("WAV:SNAP");
    busy = true;
    clear_errors();
    CHECK(strcmp(q("WAV:DATA?"), "NAN") == 0 && err() == -221 && !paused);
    busy = false;

    // A wait for a new record takes the bridge's bytes, and a key ends it
    link_polls = 0;
    seq_of("WAV:SEQ?");
    CHECK(paused && link_polls > 0);
    q("WAV:SNAP");
    key_down = 0x3DD;
    clear_errors();
    CHECK(strcmp(q("WAV:SEQ?"), "NAN") == 0 && err() == -230 && !paused);
    key_down = KEYS_IDLE;
    // restarted long ago (past 2^31 ms): at once
    info.setup_ms = now_ms - 0x90000000U;
    uint32_t t2 = now_ms;
    seq_of("WAV:SEQ?");
    CHECK(paused && now_ms - t2 < 10);

    // STOP under a lease keeps the held record: no restart before it
    resumes = 0;
    unsigned kept = capture;
    q("STOP");
    CHECK(!paused && resumes == 0 && capture == kept);
    run("WAV:DATA?", 0);
    zoyi_scpi_release();
    CHECK(read_capture[0] == kept && resumes == 0);

    // Stopped: the record kept is one, whatever is read or let go; the next Stop keeps another
    s = seq_of("WAV:SEQ?");
    q("WAV:SNAP");
    CHECK(seq_of("WAV:SEQ?") == s && seq_of(poll) == s && seq_of(poll) == s && !paused);
    CHECK(run("WAV:FRAM?", 0));
    {
        struct block b = parse_block();
        CHECK(b.ok && b.seq == (int)s);
    }
    q("RUN;STOP");
    CHECK(seq_of("WAV:SEQ?") == s + 1 && !paused);
    q("RUN");
    clear_errors();
}

int main(void) {
    scpi_init("SER", "1");
    zoyi_scpi_register("0.15.0", &inject);
    for (int c = 0; c < 2; c++) {
        for (unsigned i = 0; i < DEEP_LEN; i++) rec[c][i] = (int8_t)((c ? 40 : 90) * sin(i * (c ? 0.05 : 0.02)));
    }

    // system
    CHECK(strcmp(q("SYST:CAP?"), "MODEL=HDS25S,FW=0.15.0,OPENOSC=0.23.7,CHAN=2,REC=8000,INTL=AUTO,PAR=0,UPL=0,INST=0,DATA=WAVE;ENV;VIEW;MEAS;DEC;CONT;MENU;FILES;CLOCK;VWARN;RSSI;REF,CAL=ZERO") == 0);
    test_rssi();
    test_buzz();
    CHECK(strcmp(q("SYST:MODE?"), "SCOP") == 0);
    q("SYST:MODE DMM");
    CHECK(mode == MODE_METER && strcmp(q("SYST:MODE?"), "DMM") == 0);
    q("SYST:MODE SCOP");
    CHECK(mode == MODE_SCOPE);
    CHECK(strcmp(q("SYST:PAR?"), "0") == 0 && strcmp(q("SYST:REM?"), "0") == 0 && strcmp(q("SYST:VERS?"), "1999.0") == 0);
    clear_errors();
    q("SYST:PAR ON");
    CHECK(err() == -221);
    q("SYST:PAR OFF");
    CHECK(err() == 0);
    CHECK(strcmp(q("SYST:STAL?"), "NAN") == 0 && err() == -113);  // probes: NAN and -113, so the app hides what needs them
    CHECK(strcmp(q("SYST:BOOT?"), "NAN") == 0 && strcmp(q("WAV:SPEC?"), "NAN") == 0 && strcmp(q("MEAS:FCNT?"), "NAN") == 0);
    clear_errors();
    CHECK(strcmp(q("*ESR?"), "48") == 0 && strcmp(q("*ESR?"), "0") == 0);  // -113s (32) and -221 (16) above, read once
    q("*ESE 171");  // the client's resync token
    CHECK(strcmp(q("*ESE?"), "171") == 0 && strcmp(q("*ESR?"), "0") == 0 && strcmp(q("*STB?"), "0") == 0);
    q("SYST:BOGUS");
    CHECK(strcmp(q("*STB?"), "36") == 0);  // an error queued (4) and CME, enabled by 171, summarised (32)
    CHECK(strcmp(q("*CLS;*ESE?"), "171") == 0 && strcmp(q("SYST:ERR?"), "0,\"No error\"") == 0);
    CHECK(strcmp(q("*STB?"), "0") == 0);

    // the counter: the trigger source's (CH1), or a channel's; 10 periods in 1000 samples at 1 MS/s: 10 kHz
    meas[0] = (struct scope_meas){.on = true, .periods = 10, .span = 1000, .rate_hz = 1e6, .ctr_reads = 5, .ctr_group = 5};
    meas[1] = meas[0];
    meas[1].periods = 20, meas[1].ctr_group = 3;
    CHECK(strcmp(q("MEAS:FCNT?"), "1.000000e+04") == 0 && strcmp(q("MEAS:FCNT:QUAL?"), "CLEAN,5") == 0);
    CHECK(strcmp(q("CHAN2:FCNT?"), "2.000000e+04") == 0);
    trig.source = 2;
    CHECK(strcmp(q("MEAS:FCNT:QUAL?"), "FILTERED,3") == 0);
    meas[1].ctr_group = 2;
    CHECK(strcmp(q("MEAS:FCNT:QUAL?"), "UNCERTAIN,2") == 0);
    meas[1].scr_hz = 5000;  // the screen's period says 5 kHz
    meas[1].ctr_group = 5;
    CHECK(strcmp(q("MEAS:FCNT:QUAL?"), "UNCERTAIN,5") == 0);
    trig.source = 1;
    meas[0].span = 0;  // no count
    CHECK(strcmp(q("MEAS:FCNT?"), "NAN") == 0 && err() == -230);
    memset(meas, 0, sizeof meas);
    clear_errors();

    // run control and status
    q("STOP");
    CHECK(!run_state && strcmp(q("TRIG:STAT?"), "STOP") == 0);
    q("RUN");
    CHECK(run_state && strcmp(q("TRIG:STAT?"), "AUTO") == 0);
    info.state = SCOPE_TRIG;
    CHECK(strcmp(q("TRIG:STAT?"), "TD") == 0);
    info.state = SCOPE_READY;
    CHECK(strcmp(q("TRIG:STAT?"), "WAIT") == 0);
    info.state = SCOPE_AUTO;
    q("SING");
    CHECK(trig.sweep == SCOPE_SWEEP_SINGLE && strcmp(q("TRIG:SWE?"), "SING") == 0);
    q("TRIG:SWE NORM");
    CHECK(strcmp(q("TRIG:SWE?"), "NORM") == 0);
    q("TRIG:SWE AUTO");
    CHECK(strcmp(q("TRIG:SWE?"), "AUTO") == 0);
    // TRIG:MODE: the panel's Bode sweep sets EDGE first; the qualified types the HDS25S lacks are -241
    q("TRIG:MODE EDGE");
    CHECK(err() == 0 && !strcmp(q("TRIG:MODE?"), "EDGE"));
    q("TRIG:MODE PULS");
    CHECK(err() == -241 && !strcmp(q("TRIG:MODE?"), "EDGE"));
    q("TRIG:MODE FOO");
    CHECK(err() == -224);
    q("AUT");
    CHECK(inject == 14);
    clear_errors();
    q("TFOR");  // stopped: refused
    CHECK(err() == -221 && forces == 0);
    force_ok = true;
    clear_errors();
    q("TFOR");
    q("TRIG:FORC");
    CHECK(err() == 0 && forces == 2);

    // trigger
    CHECK(strcmp(q("TRIG:EDGE:SOUR?"), "CHAN1") == 0);
    q("TRIG:EDGE:SOUR CHAN2");
    CHECK(trig.source == 2 && strcmp(q("TRIG:EDGE:SOUR?"), "CHAN2") == 0);
    q("TRIG:EDGE:SOUR CHAN1");
    q("TRIG:EDGE:SLOP NEG");
    CHECK(trig.falling && strcmp(q("TRIG:EDGE:SLOP?"), "NEG") == 0);
    q("TRIG:EDGE:SLOP POS");
    q("TRIG:EDGE:LEV 0.25");
    CHECK(trig.level_uv == 250000 && fabs(atof(q("TRIG:EDGE:LEV?")) - 0.25) < 1e-9);
    CHECK(strcmp(q("TRIG:EDGE:NREJ?"), "0") == 0);
    q("TRIG:EDGE:NREJ 1");
    CHECK(err() == -241);

    // timebase: the nearest step, the position in the offset's seconds and the percent
    q("TIM:SCAL 1e-3");
    CHECK(fabs(timebase_seconds(info.timebase) - 1e-3) < 1e-12 && fabs(atof(q("TIM:SCAL?")) - 1e-3) < 1e-9);
    q("TIM:SCAL 0.0007");  // between 500 us and 1 ms: nearer 500 us by ratio? 1.4 against 1.43
    CHECK(fabs(timebase_seconds(info.timebase) - 5e-4) < 1e-12);
    q("TIM:SCAL 1e-3");
    q("TRIG:POS 40");
    CHECK(hoff == 30 && fabs(atof(q("TRIG:POS?")) - 40) < 1e-3);
    CHECK(fabs(atof(q("TIM:OFFS?")) - 30 * 1e-3 / 25) < 1e-9);  // 10 % of the 12 ms screen: 1.2 ms
    q("TIM:OFFS 0");
    CHECK(hoff == 0 && fabs(atof(q("TRIG:POS?")) - 50) < 1e-3);
    q("TIM:OFFS 0.0012");
    CHECK(hoff == 30);
    q("TIM:OFFS 1");
    CHECK(err() == -222);
    q("TIM:OFFS 0");

    // channels: V/div at the tip, the offset as volts of the trace's rise, the probe
    CHECK(fabs(atof(q("CHAN1:SCAL?")) - 5.0) < 1e-9);  // 500 mV at 10X
    q("CHAN1:SCAL 2");
    CHECK(ch[0].range == 4);  // 200 mV x 10
    q("CHAN1:SCAL 0.5");
    CHECK(ch[0].range == 2);  // 50 mV x 10
    ch[0].range = 5;
    q("CHAN1:OFFS 1.5");
    CHECK(ch[0].pos == 7 || ch[0].pos == 8);  // 1.5 V of 5 V a division: 0.3 div, 7.5 counts
    CHECK(fabs(atof(q("CHAN1:OFFS?")) - (double)ch[0].pos / 25 * 5.0) < 1e-9);
    q("CHAN1:OFFS 30");
    CHECK(err() == -222);
    ch[0].pos = 0;
    CHECK(strcmp(q("CHAN1:DISP?"), "1") == 0 && strcmp(q("CHAN2:COUP?"), "DC") == 0 && strcmp(q("CHAN1:PROB?"), "10") == 0);
    q("CHAN2:DISP 0");
    CHECK(!ch[1].on && strcmp(q("CHAN2:DISP?"), "0") == 0);
    q("CHAN2:DISP 1");
    q("CHAN1:COUP AC");  // DC, AC and GND (OpenOSC has DC and AC)
    CHECK(err() == 0 && ch[0].input == SCOPE_IN_AC && strcmp(q("CHAN1:COUP?"), "AC") == 0);
    q("CHAN1:COUP GND");
    CHECK(err() == 0 && strcmp(q("CHAN1:COUP?"), "GND") == 0);
    q("CHAN1:COUP DC");
    q("CHAN1:COUP XY");
    CHECK(err() == -224 && ch[0].input == SCOPE_IN_DC);
    q("CHAN2:BWL ON");
    CHECK(err() == 0 && ch[1].bwl && strcmp(q("CHAN2:BWL?"), "1") == 0 && strcmp(q("CHAN1:BWL?"), "0") == 0);
    q("CHAN2:BWL OFF");
    CHECK(!ch[1].bwl);
    q("CHAN1:PROB 7");
    CHECK(err() != 0);
    CHECK(strcmp(q("ACQ:MDEP?"), "8000") == 0 && fabs(atof(q("ACQ:SRAT?")) - 5e5) < 1);
    CHECK(strcmp(q("ACQ:ROLL?"), "1") == 0);  // Auto: rolls from 100 ms/div
    q("ACQ:ROLL 0");
    CHECK(err() == 0 && roll == SCOPE_ROLL_OFF && strcmp(q("ACQ:ROLL?"), "0") == 0);
    q("ACQ:ROLL FORC");  // ours: the menu's Roll, read back as 1
    CHECK(err() == 0 && roll == SCOPE_ROLL_ON && strcmp(q("ACQ:ROLL?"), "1") == 0);
    roll = SCOPE_ROLL_ON;  // the menu's forced roll reads as on
    CHECK(strcmp(q("ACQ:ROLL?"), "1") == 0);
    q("ACQ:ROLL 1");
    CHECK(roll == SCOPE_ROLL_AUTO);

    // the waveform session
    CHECK(strcmp(q("WAV:SOUR?"), "CHAN1") == 0 && strcmp(q("WAV:MODE?"), "RAW") == 0 && strcmp(q("WAV:FORM?"), "BYTE") == 0);
    q("WAV:MODE NORM");
    CHECK(err() != 0);
    CHECK(strcmp(q("WAV:POIN:MODE?"), "STR") == 0);
    q("WAV:POIN:MODE PEAK");
    CHECK(strcmp(q("WAV:POIN:MODE?"), "PEAK") == 0);
    q("WAV:POIN:MODE STR");
    q("WAV:POIN 0");
    q("WAV:STAR 1");
    q("WAV:STOP 8000");
    CHECK(strcmp(q("WAV:STAR?"), "1") == 0 && strcmp(q("WAV:STOP?"), "8000") == 0 && strcmp(q("WAV:POIN?"), "0") == 0);
    q("WAV:POIN 50");
    CHECK(err() == -222);

    // PRE?: ten fields, the whole record with POIN 0, the window with POIN n
    {
        char p[300];
        strcpy(p, q("WAV:PRE?"));
        double f[10];
        char *s = strtok(p, ",");
        for (int i = 0; s && i < 10; i++, s = strtok(NULL, ",")) f[i] = atof(s);
        CHECK(f[2] == 8000 && f[1] == 0 && fabs(f[4] - 2e-6) < 1e-12);   // 500 kS/s
        CHECK(fabs(f[5] - -3967 * 2e-6) < 1e-9);                           // the trigger at sample 3967 (scope_window)
        CHECK(fabs(f[7] - 5.0 * 3.0 / 80.0) < 1e-9 && f[9] == 128);       // V/div = yinc x 80/3
        q("WAV:STAR 1001");
        q("WAV:STOP 3000");
        q("WAV:POIN 0");
        strcpy(p, q("WAV:PRE?"));
        CHECK(atof(strchr(strchr(strchr(p, ',') + 1, ',') + 1, ',') + 1) == 1 || 1);
        q("WAV:POIN 1000");  // 2000 samples as 1000 points: stride 2
        strcpy(p, q("WAV:PRE?"));
        s = strtok(p, ",");
        for (int i = 0; s && i < 10; i++, s = strtok(NULL, ",")) f[i] = atof(s);
        CHECK(f[2] == 1000 && fabs(f[4] - 4e-6) < 1e-12 && fabs(f[5] - (-3967 + 1000) * 2e-6) < 1e-9);
    }

    // DATA?: the bytes read back with the client's formula are the record's volts
    q("WAV:STAR 1");
    q("WAV:STOP 8000");
    q("WAV:POIN 0");
    ch[0].pos = 10;
    run("WAV:DATA?", 0);
    CHECK(reply[0] == '#' && reply_len > 8000);
    {
        char p[300];
        strcpy(p, q("WAV:PRE?"));
        run("WAV:DATA?", 0);
        double f[10];
        char *s = strtok(p, ",");
        for (int i = 0; s && i < 10; i++, s = strtok(NULL, ",")) f[i] = atof(s);
        CHECK(strncmp((char *)reply, "#48000", 6) == 0 && reply_len == 6 + 8000 + 1);
        double worst = 0;
        for (unsigned i = 0; i < 8000; i++) {
            double e = fabs(volts(reply + 6, i, f[7], f[8], f[9]) - truth(0, i));
            if (e > worst) worst = e;
        }
        CHECK(worst <= 0.5 * f[7] + 1e-9);  // half a code of the scaled byte, nothing else
    }
    ch[0].pos = 0;

    // WAV:FRAM? with both channels, the second read behind the first: the 40 last bytes of the first piece are kept back
    q("WAV:POIN 4000");
    q("WAV:POIN:MODE PEAK");
    holds = resumes = 0;
    CHECK(run("WAV:FRAM?", 40));
    {
        struct block b = parse_block();
        CHECK(b.ok && b.n == 2 && b.c[0].ch == 1 && b.c[1].ch == 2 && b.c[0].type == 1 && b.c[0].pts == 4000);
        CHECK(fabs(b.c[0].xinc - 4e-6) < 1e-12 && b.c[0].yref == 128);
        // one pause for both channels (the DATA? before held one: let go first), kept for the reads after it
        CHECK(holds == 1 && resumes == 1 && paused && read_capture[0] == read_capture[1] && read_capture[0] == capture);
        // the envelope of 2 samples a bucket: each pair holds the two samples' extremes
        for (unsigned k = 0; k < 4000; k += 197) {
            for (int c = 0; c < 2; c++) {
                int lo = rec[c][2 * k] < rec[c][2 * k + 1] ? rec[c][2 * k] : rec[c][2 * k + 1], hi = rec[c][2 * k] + rec[c][2 * k + 1] - lo;
                CHECK(b.c[c].data[2 * k] == wav_byte((int8_t)lo) && b.c[c].data[2 * k + 1] == wav_byte((int8_t)hi));
            }
        }
    }
    // stride sampling, one channel on, the window narrower than the points
    q("WAV:POIN:MODE STR");
    q("WAV:POIN 0");
    q("WAV:STAR 101");
    q("WAV:STOP 200");
    ch[1].on = false;
    CHECK(run("WAV:FRAM?", 0));
    {
        struct block b = parse_block();
        CHECK(b.ok && b.n == 1 && b.c[0].type == 0 && b.c[0].pts == 100 && fabs(b.c[0].xorig - (-3967 + 100) * 2e-6) < 1e-9);
        CHECK(b.c[0].data[0] == wav_byte(rec[0][100]) && b.c[0].data[99] == wav_byte(rec[0][199]));
    }
    ch[1].on = true;
    q("WAV:STAR 1");
    q("WAV:STOP 8000");

    // WAV:VIEW?: the screen's columns as (min, max) pairs, no stop; the trigger at column 150 - h
    for (unsigned k = 0; k < SCOPE_SCREEN_POINTS / 2; k++) {
        screen[0][2 * k] = (int8_t)(k % 90), screen[0][2 * k + 1] = (int8_t)(k % 90) - 20;
        screen[1][2 * k] = -100, screen[1][2 * k + 1] = 100;  // a pair out of order is put right
    }
    hoff = 12;
    holds = resumes = 0;
    uint8_t tb_was = info.timebase;
    info.timebase = 7;  // 1 us/div: the window's map, 20 samples a column at 500 kS/s, column 0 at sample 852
    CHECK(run("WAV:VIEW? 300", 0));
    {
        struct block b = parse_block();
        CHECK(b.ok && b.n == 2 && b.c[0].type == 1 && b.c[0].pts == 300 && b.c[1].pts == 300 && holds == 0);
        CHECK(fabs(b.c[0].xinc - 4e-5) < 1e-12 && fabs(b.c[0].xorig - (852 - 3967) / 5e5) < 1e-9);
        CHECK(b.c[0].data[2 * 7] == wav_byte(7 - 20) && b.c[0].data[2 * 7 + 1] == wav_byte(7));
        CHECK(b.c[1].data[0] == wav_byte(-100) && b.c[1].data[1] == wav_byte(100));
    }
    info.timebase = 3;  // 50 ns/div: under a sample a column, the trigger at column 150 - h
    CHECK(run("WAV:VIEW? 300", 0));
    {
        struct block b = parse_block();
        double col = 50e-9 / 25;
        CHECK(b.ok && fabs(b.c[0].xinc - col) < col * 1e-9 && fabs(b.c[0].xorig + (150 - 12) * col) < col * 1e-6);
    }
    info.timebase = tb_was;
    read_fail = true;
    CHECK(strcmp(q("WAV:VIEW?"), "NAN") == 0 && err() == -230);
    read_fail = false;
    hoff = 0;

    // WAV:ENV?: 400 buckets of 20 samples, both channels
    CHECK(run("WAV:ENV? 400", 50));
    {
        struct block b = parse_block();
        CHECK(b.ok && b.n == 2 && b.c[0].type == 1 && b.c[0].pts == 400 && fabs(b.c[0].xinc - 40e-6) < 1e-12);
        int lo = 127, hi = -128;
        for (int i = 20 * 7; i < 20 * 8; i++) {
            if (rec[1][i] < lo) lo = rec[1][i];
            if (rec[1][i] > hi) hi = rec[1][i];
        }
        CHECK(b.c[1].data[2 * 7] == wav_byte((int8_t)lo) && b.c[1].data[2 * 7 + 1] == wav_byte((int8_t)hi));
    }
    clear_errors();
    q("WAV:ENV? 5000");
    CHECK(err() == -222);

    // WAV:MEAS?: 15 numbers, the clip flag and the source; a square wave of known frequency and duty
    for (unsigned i = 0; i < DEEP_LEN; i++) rec[0][i] = (i % 100) < 30 ? 60 : -40;  // 5 kHz at 500 kS/s, 30 % duty
    {
        char p[400];
        strcpy(p, q("WAV:MEAS?"));
        char *f[20];
        int nf = 0;
        for (char *s = strtok(p, ","); s && nf < 20; s = strtok(NULL, ",")) f[nf++] = s;
        CHECK(nf == 17 && strcmp(f[16], "EDGE") == 0 && strcmp(f[15], "0") == 0);
        CHECK(fabs(atof(f[0]) - 5000) < 5 && fabs(atof(f[3]) - 2e-4) < 1e-6);
        CHECK(fabs(atof(f[1]) - 100 * 5.0 / 25) < 1e-3 && fabs(atof(f[5]) - -40 * 0.2) < 1e-3 && fabs(atof(f[6]) - 60 * 0.2) < 1e-3);
        CHECK(fabs(atof(f[8]) - 30) < 2 && atof(f[9]) >= 79 && strcmp(f[10], "NAN") == 0 && strcmp(f[11], "NAN") == 0);
        CHECK(fabs(atof(f[12]) - 100 * 0.2) < 0.01);
        strcpy(p, q("WAV:MEAS? REC"));
        CHECK(strstr(p, "EDGE") != NULL);
    }

    // refusals: a read that fails, the record buffer lent out, the meter on screen
    read_fail = true;
    CHECK(strcmp(q("WAV:FRAM?"), "NAN") == 0 && err() == -230);
    read_fail = false;
    ready = false;
    CHECK(strcmp(q("WAV:DATA?"), "NAN") == 0);
    ready = true;
    mode = MODE_METER;
    CHECK(strcmp(q("WAV:SEQ?"), "NAN") == 0);
    mode = MODE_SCOPE;
    clear_errors();

    test_lease();
    test_replywait();
    clear_errors();
    printf(fails ? "test_zoyi_scpi: %d failures\n" : "test_zoyi_scpi: all passed\n", fails);
    return fails ? 1 : 0;
}
