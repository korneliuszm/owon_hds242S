// Serial decode over SCPI (docs/scpi.md "Serial decode"); the record itself is read with WAV:DATA? (zoyi_scpi.c)
#include "decode_scpi.h"

#include <string.h>

#include "autouart_app.h"
#include "decode_csv.h"
#include "deepread.h"
#include "hot.h"
#include "scope.h"
#include "scpi.h"
#include "uart_scpi.h"
#include "usb.h"

static struct dec_cfg {
    enum decode_proto proto;
    uint32_t baud;  // 0: detect
    struct uart_fmt fmt;
    uint8_t invert;
    uint8_t uart_src, sda, clk;  // channels; SCL and SPI data are on the other one
    struct spi_cfg spi;
    uint8_t rs485_rx, rs485_inv;  // RS-485: one channel (else CH1 - CH2); idle low
    struct lin_cfg lin;
    uint32_t can_rate;   // CAN's bit rate, 0: detect
    uint16_t can_sp;     // its sample point, per mille
    uint32_t can_drate;  // CAN FD's data phase (BRS)
    uint16_t can_dsp;
    uint8_t can_diff;    // CANH - CANL; else RXD on uart_src
} cfg = {DECODE_OFF, 0, {8, UART_PARITY_NONE, 1}, false, 1, 1, 1, {0, false, 8}, 0, 0,
         .lin = {.len = {[0x3C] = 8, [0x3D] = 8}},  // the diagnostic frames' 8 bytes, as OpenOSC
         .can_sp = 750, .can_drate = 2000000, .can_dsp = 750};  // OpenOSC's defaults

#define BITS_MAX 65536U  // samples a whole record has: one channel's, or half of it for each of two
static uint8_t bits[BITS_MAX / 8U];  // the decoded lines, thresholded; a short record's CH2 on its way to CH1 - CH2
static struct dec_item items[DECODE_MAX];
static struct dec_result res = {items, DECODE_MAX, 0, false, 0, 0, 0, 0};
static struct decode_status st;
static bool (*gate)(void);  // false while deep_buffer() is lent to another screen (main.c: the meter's trend)
static void (*tap_fn)(const struct decode_tap *);
#ifdef BOARD_HDS242S_V12
static uint8_t crc_detail[DECODE_MAX];
#else
#define crc_detail NULL
#endif
bool decode_modbus_inv(void) { return cfg.rs485_inv; }
static uint32_t cap_n, raw_n;  // the record's samples, and the UART bytes before Modbus's grouping
static uint32_t done_key;   // the stop and the probes it was made with, and the settings
static struct dec_cfg done_cfg;
static enum decode_state done_state;  // and what it gave
static bool fresh;          // res and st come from a decode with the present settings (DEC:DATA? replies them)
static bool can_inv;        // CAN last read right the other way round only
static uint8_t can_miss;    // running captures since a CAN frame read right
static uint32_t auto_baud;  // UART's rate last detected, for the UART trigger; 0: none

static void stale(void) {  // a setting changed: the last result no longer answers for it
    au_invalidate();
    fresh = can_inv = false;
    can_miss = 0;
    st.state = DECODE_NONE;
}

void decode_set_tap(void (*tap)(const struct decode_tap *)) { tap_fn = tap; }
void decode_scpi_gate(bool (*allowed)(void)) { gate = allowed; }
static bool closed(void) { return gate && !gate(); }
bool decode_scpi_ready(void) { return !closed(); }

void decode_status(struct decode_status *s) { *s = st; }

enum decode_proto decode_proto(void) { return cfg.proto; }
void decode_set_proto(enum decode_proto p) {
    cfg.proto = p;
    stale();
}
uint32_t decode_baud(void) { return cfg.proto == DECODE_CAN ? cfg.can_rate : cfg.baud; }
void decode_set_baud(uint32_t baud) {
    if (cfg.proto != DECODE_CAN && !baud) auto_baud = 0;  // Auto chosen: found anew
    *(cfg.proto == DECODE_CAN ? &cfg.can_rate : &cfg.baud) = baud;
    stale();
}

int decode_source(void) {
    return cfg.proto == DECODE_I2C ? cfg.sda : cfg.proto == DECODE_SPI ? cfg.clk : cfg.uart_src;
}

void decode_uart_format(struct uart_fmt *f) { *f = cfg.fmt; }
bool decode_rx(void) { return cfg.proto == DECODE_CAN ? !cfg.can_diff : cfg.rs485_rx; }
void decode_set_rx(bool rx) {
    if (cfg.proto == DECODE_CAN) cfg.can_diff = !rx;
    else cfg.rs485_rx = rx;
    stale();
}

SLOW void decode_defaults(void) {
    cfg.rs485_rx = cfg.can_diff = 0;
    cfg.baud = cfg.can_rate = auto_baud = 0;
    stale();
}

SLOW bool decode_serial_auto(void) { return !cfg.baud; }

SLOW void decode_serial_line(struct scope_serial_line *l, int ch) {
    enum decode_proto p = cfg.proto;
    bool rs485 = p == DECODE_RS485 || p == DECODE_MODBUS, lin = p == DECODE_LIN;
    l->baud = cfg.baud ? cfg.baud : auto_baud;
    l->bits = lin ? 8U : cfg.fmt.bits;
    l->parity = lin ? 0U : (uint8_t)cfg.fmt.parity;  // enum uart_parity: none, odd, even
    l->inverted = p == DECODE_RS232 || (!rs485 && !lin && cfg.invert);
    if (rs485) l->inverted = (cfg.rs485_inv != 0) != (!cfg.rs485_rx && ch == 2);  // of CH1 - CH2, CH2 is the inverse
}

void decode_set_source(int ch) {
    if (ch != 1 && ch != 2) return;
    stale();
    if (cfg.proto == DECODE_I2C) cfg.sda = (uint8_t)ch;
    else if (cfg.proto == DECODE_SPI) cfg.clk = (uint8_t)ch;
    else cfg.uart_src = (uint8_t)ch;
}

// A decoded line: one channel, or CH1 - CH2 in volts as half counts of CH1's V/div (two traces at +-4 div still fit)
struct line {
    int ch;  // 0: CH1 - CH2
    int pos[2];
    float k;  // CH2's counts in CH1's
};

static struct line line_of(int ch) {
    struct line l = {.ch = ch};
    if (ch) return l;
    struct scope_channel a, b;
    scope_channel(1, &a);
    scope_channel(2, &b);
    l.pos[0] = a.rec_pos;
    l.pos[1] = b.rec_pos;
    l.k = (float)scope_range_mv(b.rec_range) * (float)b.probe / ((float)scope_range_mv(a.rec_range) * (float)a.probe);
    return l;
}

// N of the line's values from FIRST into deep_buffer(). CH2's go behind CH1's, or into `bits` where they don't fit (a
// record of one piece, thresholded afterwards).
static bool fetch(const struct line *l, uint32_t first, unsigned n) {
    int8_t *raw = deep_buffer(), *two = n > DEEP_LEN / 2U ? (int8_t *)bits : raw + DEEP_LEN / 2U;
    if (deep_read_at(l->ch ? l->ch : 1, raw, first, n) != (int)n) return false;
    if (l->ch) return true;
    if (deep_read_at(2, two, first, n) != (int)n) return false;
    for (unsigned i = 0; i < n; i++) {
        float v = ((float)(raw[i] - l->pos[0]) - l->k * (float)(two[i] - l->pos[1])) * 0.5f;
        raw[i] = (int8_t)(v >= 127.0f ? 127 : v <= -128.0f ? -128 : (int)(v + (v < 0 ? -0.5f : 0.5f)));
    }
    return true;
}

static uint32_t hist[256];  // of the values, for the levels: 1 KB is too much for the stack here

// A record past the buffer (our gateware's), read twice in pieces: for the levels, then against them
static enum decode_state grab_long(const struct line *l, int slot, bool invert, uint8_t *b, uint32_t n) {
    memset(hist, 0, sizeof hist);
    unsigned piece = l->ch ? DEEP_LEN : DEEP_LEN / 2U;
    const int8_t *raw = deep_buffer();
    for (uint32_t i = 0; i < n; i += piece) {
        unsigned m = n - i < piece ? n - i : piece;
        if (!fetch(l, i, m)) return DECODE_TIMEOUT;
        dig_count(raw, m, hist);
        uart_link_poll();  // the bridge's bytes into the line queue (no command runs): its ring holds 14 ms
    }
    if (!dig_hist_levels(hist, n, &st.lv[slot])) return DECODE_NOSIGNAL;
    int state = 0;
    for (uint32_t i = 0; i < n; i += piece) {
        unsigned m = n - i < piece ? n - i : piece;
        if (!fetch(l, i, m)) return DECODE_TIMEOUT;
        if (i == 0) state = raw[0] > (st.lv[slot].lo + st.lv[slot].hi) / 2;
        dig_threshold_on(raw, m, &st.lv[slot], invert, b + i / 8U, &state);
        uart_link_poll();
    }
    return DECODE_OK;
}

// The line's whole record, thresholded. PAIR: two lines share `bits`, SLOT (0, 1) says which half.
static enum decode_state grab(int ch, bool pair, int slot, bool invert, struct dig *d) {
    struct line l = line_of(ch);
    uint32_t most = pair ? BITS_MAX / 2U : BITS_MAX, n = st.len < most ? st.len : most;
    uint8_t *b = bits + (slot ? BITS_MAX / 16U : 0U);
    d->bits = b;
    d->n = n;
    if (!slot) cap_n = n;
    if (!n) return DECODE_TIMEOUT;
    bool held = (n > DEEP_LEN || !ch) && deep_hold();  // the reads from one record
    enum decode_state s = DECODE_OK;
    if (n > DEEP_LEN) s = grab_long(&l, slot, invert, b, n);
    else if (!fetch(&l, 0, n)) s = DECODE_TIMEOUT;
    if (held) deep_resume(true);
    if (n > DEEP_LEN || s != DECODE_OK) return s;
    memset(hist, 0, sizeof hist);
    dig_count(deep_buffer(), n, hist);
    if (!dig_hist_levels(hist, n, &st.lv[slot])) return DECODE_NOSIGNAL;
    dig_threshold(deep_buffer(), n, &st.lv[slot], invert, b);
    return DECODE_OK;
}

#define CAN_LOOK 4U   // running captures (0.5 s each) between looks the other way round at a line that reads neither way
#define CAN_KEEP 20U  // and without a frame until a line found the other way round is taken as the input has it again

// CAN as the input has it; where no frame reads right so, the other way round if one does (CANH alone on a probe,
// CANH - CANL with the leads swapped). Without one either way, the way last found stays, so the tag doesn't flicker.
SLOW static void run_can(const struct dig *d, const struct can_cfg *c) {
    can_decode(d, c, &res);
    if (res.good) {
        can_inv = false;
        can_miss = 0;
        return;
    }
    struct scope_info si;
    scope_info(&si);
    bool look = can_inv || !si.running || can_miss % CAN_LOOK == 0;
    if (si.running) can_miss++;
    if (!look) return;
    for (uint32_t i = 0; i < (d->n + 7U) / 8U; i++) bits[i] = (uint8_t)~bits[i];  // D's
    if (!can_inv) {
        struct dec_result none = {0};  // no room for items: RES keeps the first reading's
        can_decode(d, c, &none);
        if (!none.good) return;
    }
    can_decode(d, c, &res);
    st.inverted = true;
    if (res.good) can_miss = 0;
    can_inv = can_miss < CAN_KEEP;
}

// D's frames at BAUD: how many, and in BAD those with a framing error. The list is left empty
SLOW static unsigned frames_at(const struct dig *d, uint32_t baud, unsigned *bad) {
    static const struct uart_fmt lin = {8, UART_PARITY_NONE, 1};
    float spb = (float)st.rate_hz / (float)baud;
    if (spb < UART_MIN_SPB) return 0;
    uart_decode(d, spb, cfg.proto == DECODE_LIN ? &lin : &cfg.fmt, &res);
    unsigned n = res.n;
    *bad = 0;
    for (unsigned i = 0; i < n; i++) *bad += (res.item[i].flags & DEC_F_FRAMING) != 0;
    dec_reset(&res);
    return n;
}

// At least 3 of D's pulses, and a quarter of them, are shorter than LEN samples: a faster line's bits, not a few of noise
SLOW static bool many_shorter(const struct dig *d, float len) {
    unsigned all = 0, less = 0;
    uint32_t i = dig_find(d, 0, !dig_at(d, 0));  // the first and last are cut off
    while (i < d->n) {
        uint32_t j = dig_find(d, i, !dig_at(d, i));
        if (j >= d->n) break;
        all++;
        less += (float)(j - i) < len;
        i = j;
    }
    return less >= 3U && less * 4U >= all;
}

// The rate just detected, for the UART trigger: taken where it reads at least half of the frames, and in another's place
// where that one reads them worse (0xCC alone looks like half its rate and reads as well), or for a faster one where many
// pulses are too short for it: such a line's frames, standing apart, read without an error at the slower rate too
SLOW static void note_baud(const struct dig *d) {
    uint32_t off = st.baud > auto_baud ? st.baud - auto_baud : auto_baud - st.baud;
    unsigned bad, was_bad;
    if (off <= auto_baud / 32U) return;  // the same, as near as it is measured
    unsigned n = frames_at(d, st.baud, &bad);
    if (!n || bad * 2U > n) return;
    if (auto_baud) {
        unsigned was = frames_at(d, auto_baud, &was_bad);
        float mid = 0.5f * (float)st.rate_hz * (1.0f / (float)st.baud + 1.0f / (float)auto_baud);
        if (st.baud > auto_baud ? (!was || was_bad <= bad) && !many_shorter(d, mid) : was && was_bad <= bad) return;
    }
    auto_baud = st.baud;
}

// UART, RS-232, RS-485, LIN and CAN: one line (or CH1 - CH2) at the set or detected rate
static enum decode_state run_serial(void) {
    struct dig d;
    enum decode_proto p = cfg.proto;
    bool rs485 = p == DECODE_RS485 || p == DECODE_MODBUS;
    bool diff = p == DECODE_CAN ? cfg.can_diff : rs485 && !cfg.rs485_rx;
    bool invert = p == DECODE_RS232 ? true                 // always, as TIA-232 has it
                  : rs485 ? cfg.rs485_inv
                  : p == DECODE_CAN   ? diff               // CANH - CANL is high when dominant
                  : p == DECODE_LIN   ? false              // LIN idles high
                                      : cfg.invert;
    enum decode_state s = grab(diff ? 0 : cfg.uart_src, false, 0, invert, &d);
    if (s != DECODE_OK) return s;
    float spb;
    uint32_t set = decode_baud();
    if (set) {
        spb = (float)st.rate_hz / (float)set;
        st.baud = set;
    } else {
        spb = uart_bit_samples(&d);
        if (spb <= 0) return DECODE_NOSIGNAL;
        float rate = (float)st.rate_hz / spb;
        st.baud = p == DECODE_CAN ? can_snap_rate(rate) : uart_snap_baud(rate);
        spb = (float)st.rate_hz / (float)st.baud;
    }
    if (spb < UART_MIN_SPB) return DECODE_SLOW;
    if (!set && p != DECODE_CAN) note_baud(&d);
    if (p == DECODE_LIN) lin_decode(&d, spb, &cfg.lin, &res);
    else if (p == DECODE_CAN) {
        struct can_cfg c = {spb, (float)cfg.can_sp / 1000.0f, (float)st.rate_hz / (float)cfg.can_drate,
                            (float)cfg.can_dsp / 1000.0f};
        if (c.dspb > spb) c.dspb = spb;  // never slower than the nominal rate (an AUTO one above the data rate)
        run_can(&d, &c);
    }
    else uart_decode(&d, spb, &cfg.fmt, &res);
    raw_n = res.n;
    if (p == DECODE_MODBUS) modbus_frames_meta(&res, d.n, spb, &cfg.fmt, st.baud, (float)st.rate_hz / 1e6f, crc_detail);
    return DECODE_OK;
}

// 1-Wire, IR, WS2812: one line on the UART source channel, read by the protocol's own timing
static enum decode_state run_single(void) {
    struct dig d;
    enum decode_state s = grab(cfg.uart_src, false, 0, false, &d);
    if (s != DECODE_OK) return s;
    float spus = (float)st.rate_hz / 1e6f;
    int n = cfg.proto == DECODE_IR       ? ir_decode(&d, spus, &res)
            : cfg.proto == DECODE_WS2812 ? ws2812_decode(&d, spus, &res)
                                         : onewire_decode(&d, spus, &res);
    if (n < 0) return DECODE_SLOW;
    return DECODE_OK;
}

// Both channels from one record: a running acquisition is stopped for the two reads
static enum decode_state run_pair(void) {
    struct dig a, b;
    int first = cfg.proto == DECODE_I2C ? cfg.sda : cfg.proto == DECODE_MDIO ? cfg.uart_src : cfg.clk;
    bool held = deep_hold();
    enum decode_state s = grab(first, true, 0, false, &a);
    if (s == DECODE_OK) s = grab(3 - first, true, 1, false, &b);
    deep_resume(held);
    if (s != DECODE_OK) return s;
    if (cfg.proto == DECODE_I2C) i2c_decode(&a, &b, &res);
    else if (cfg.proto == DECODE_MDIO) return mdio_decode(&a, &b, &res) < 0 ? DECODE_SLOW : DECODE_OK;
    else spi_decode(&a, &b, &cfg.spi, &res);
    return DECODE_OK;
}

#ifdef BOARD_HDS242S_V12
// HDS242S V12: a deep read waits about one record's time for the FPGA (4E), up to its 1 s limit (hds242s/docs/). A
// record longer than this is "too slow" without reading: at 50 ms/div (0.8 s records, 10 kS/s) every capture held
// the scope 0.8 s for nothing, and from 100 ms/div timed out.
#define DECODE_RECORD_MAX_MS 350U
static bool too_slow(const struct scope_window *w) {
    if (w->rate_hz <= 0) return true;
    return (double)(w->len < DEEP_LEN ? w->len : DEEP_LEN) * 1000.0 / w->rate_hz > (double)DECODE_RECORD_MAX_MS;
}
#endif

unsigned au_source(void) { return cfg.uart_src; }
void decode_apply_uart(unsigned ch, const struct au_match *m) {
    bool rs485 = cfg.proto == DECODE_RS485 || cfg.proto == DECODE_MODBUS;  // these keep their protocol: the scan read one channel
    if (!rs485) decode_set_proto(DECODE_UART);
    decode_set_source((int)ch);
    decode_set_baud(m->baud);
    cfg.fmt = m->fmt;
    if (rs485) {
        cfg.rs485_rx = 1;  // a receiver's output on that channel, as scanned
        cfg.rs485_inv = m->inv;
    } else {
        cfg.invert = m->inv;
    }
}

int decode_capture(void) {
    if (au_active()) return -1;
    struct scope_window w;
    scope_window(&w);
    struct scope_info si;
    struct scope_channel c[2];
    scope_info(&si);
    scope_channel(1, &c[0]);
    scope_channel(2, &c[1]);
    // Stopped, a long record is decoded once, not twice a second (a whole one takes some 0.1 s)
    uint32_t key = si.stops << 12 ^ (uint32_t)c[0].probe << 1 ^ (uint32_t)c[1].probe;
    key ^= (uint32_t)si.timebase * 0x9E3779B1U;  // zoomed: the list's room is in divisions (a fine one's 16 bits mixed in)
    if (!si.running && fresh && w.len > DEEP_LEN && w.len == st.len && key == done_key &&
        !memcmp(&cfg, &done_cfg, sizeof cfg)) {
        st.state = done_state;  // a try while a reply went out may have left Busy
        return st.state == DECODE_OK ? res.n : -1;
    }
    if (usb_tx_busy() || closed()) {  // the reply may still be going out of deep_buffer(), or it is lent
        st.state = DECODE_BUSY;
        return -1;
    }
    done_key = key;
    memcpy(&done_cfg, &cfg, sizeof cfg);
    dec_reset(&res);
    // A long record's list makes room for 16 divisions about its middle, 8000 values at least, as stock's record spans
    float want = 16.0f * 25.0f * (float)w.col_s * (float)w.rate_hz;
    uint32_t span = want < (float)DEEP_LEN ? DEEP_LEN : want < (float)w.len ? (uint32_t)want : w.len;
    res.keep = w.len > span ? (w.len - span) / 2U : 0;
    st.proto = cfg.proto;
    st.rate_hz = w.rate_hz;
    st.len = w.len;
    st.trig_known = !w.roll;
    st.trig = st.trig_known ? (int32_t)(w.trig < 0 ? w.trig - 0.5 : w.trig + 0.5) : 0;
    st.baud = 0;
    st.inverted = false;
    memset(st.lv, 0, sizeof st.lv);  // a one-channel decode left the second channel's levels from an earlier pair
    st.captures++;
#ifdef DECODE_RECORD_MAX_MS
    if (cfg.proto != DECODE_OFF && too_slow(&w)) {  // the read would only hold the scope up: "too slow" at once
        st.state = DECODE_SLOW;
        fresh = true;
        return -1;
    }
#endif
    cap_n = 0;
    raw_n = 0;
    st.state = cfg.proto == DECODE_OFF ? DECODE_NONE : decode_has_baud(cfg.proto) ? run_serial()
               : decode_single(cfg.proto) ? run_single()
                                          : run_pair();
    done_state = st.state;
    fresh = cfg.proto != DECODE_OFF && st.state != DECODE_TIMEOUT;
    if (tap_fn && st.state == DECODE_OK) {
        struct scope_info si;
        scope_info(&si);
        struct decode_tap t = {cfg.proto, res.item, res.n, raw_n ? raw_n : res.n,
                               cap_n, st.baud, deep_stats()->start_us, deep_stats()->ready_us, st.rate_hz, cfg.fmt, si.running, res.overflow, crc_detail};
        tap_fn(&t);
    }
    return st.state == DECODE_OK ? res.n : -1;
}

unsigned decode_items(const struct dec_item **items) {
    *items = res.item;
    return st.state == DECODE_OK && st.proto == cfg.proto ? res.n : 0;
}

unsigned decode_labels(struct dec_label *out, unsigned max) {
    struct scope_window w;
    scope_window(&w);
    if (w.col16) return dec_visible16(&res, w.start16, w.col16, w.columns, out, max);
    return dec_visible(&res, w.start, w.step, w.columns, out, max);
}

// --- replies -------------------------------------------------------------------------------------------

#define ERR_STATE -221
#define ERR_RANGE -222
#define ERR_HARDWARE -241

static void hexv(scpi_out_t *o, uint32_t v, unsigned digits) {  // at least `digits`, more if v needs them
    while (digits < 8 && v >> 4 * digits) digits++;
    for (unsigned i = digits; i-- > 0;) scpi_out_bytes(o, &"0123456789ABCDEF"[v >> 4 * i & 15], 1);
}
static void hex2(scpi_out_t *o, unsigned v) { hexv(o, v & 0xFFU, 2); }

// UART, RS-232 and RS-485 data in DEC:UART:RAD's radix (owner, 2026-12-20): ASCII as the character, a space "SP",
// CR, LF, TAB "HT" and NUL by name, anything else not printable (and full, a comma: DEC:DATA:RAW? is CSV) in hex;
// decimal 0-255. HEX (the default) as all the others.
static uint8_t radix = DECODE_HEX;
enum decode_radix decode_radix(void) { return (enum decode_radix)radix; }
void decode_set_radix(enum decode_radix r) { radix = r <= DECODE_DEC ? (uint8_t)r : (uint8_t)DECODE_HEX; }
static void radix_byte(scpi_out_t *o, unsigned v, bool full) {
    if (radix == DECODE_DEC) {
        scpi_out_int(o, (long)v);
        return;
    }
    static const struct { uint8_t c; char name[4]; } names[] = {{' ', "SP"}, {'\r', "CR"}, {'\n', "LF"}, {'\t', "HT"}, {0, "NUL"}};
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (v == names[i].c) {
            scpi_out_str(o, names[i].name);
            return;
        }
    }
    if (v > 0x20U && v < 0x7FU && !(full && v == ',')) {
        char c = (char)v;
        scpi_out_bytes(o, &c, 1);
        return;
    }
    hex2(o, v);
}

// UART/SPI: "48"; '!' after a framing error or cut-short word, '?' after a parity error.
// I2C: "S50W+", "12+", "34-P": S start, address and R/W, + ACK / - NACK, P stop.
// LIN: "ID12" the frame's ID (6 bits), data "48", "CK5A" its checksum; '?' a parity or checksum error.
// CAN: "ID123", "ID1ABCDEF0" (29 bits), 'R' a remote frame, "FD123" an FD frame; data "48"; "CK1A2B" the CRC, '?' it or FD's
// stuff count wrong, '-' (full only)
// nobody acknowledged it.
// Modbus: "A11" the address, "F03" the function, data "48", "CK1A2B" the CRC as sent (low byte first), '?' wrong;
// '!' after a framing error or a silence over 1.5 characters inside the frame.
// 1-Wire: "RST" a reset ('-' full: no presence pulse), "C33" the ROM command, data "48", "CK5A" a ROM code's CRC, '?'
// wrong; '!' a slot too long or too close.
// MDIO: "R0C.01" a read of PHY 0Ch's register 01h ("W" a write, "X" a clause 45 frame, its op after ':' when full),
// "1234" the data, '-' (full) a read no PHY answered, '!' a bad op or turnaround.
// IR: the header "NEC", "RPT" (NEC's repeat), "RC5", "RC6" ("RC6M6" another mode; 'T' after it: the toggle bit set),
// the data "00.45" address.command (NEC's 16-bit address "1234.45"; RC-6 modes past 0 the data bits in hex), '?' a
// failed NEC command check, '!' bad timing or a short frame.
// WS2812: "FF8000" green, red, blue; full: the LED's number first ("3:FF8000"), '?' a high time between the codes.
// Not full: the strip's label, without the marks (errors are drawn red) and I2C's S, ACK and P.
static void format_item(scpi_out_t *o, uint32_t v, unsigned f, enum decode_proto p, bool full) {
    if (p == DECODE_CAN && f & (DEC_F_ADDR | DEC_F_STOP)) {
        bool id = f & DEC_F_ADDR;
        scpi_out_bytes(o, !id ? "CK" : f & DEC_F_FD ? "FD" : "ID", 2);
        hexv(o, v, id ? f & DEC_F_EXT ? 8 : 3 : 4);
        if (id && f & DEC_F_READ) scpi_out_bytes(o, "R", 1);
        if (full && !id && !(f & DEC_F_ACK)) scpi_out_bytes(o, "-", 1);
        if (full && f & DEC_F_FRAMING) scpi_out_bytes(o, "!", 1);
        if (full && f & DEC_F_PARITY) scpi_out_bytes(o, "?", 1);
        return;
    }
    if (p == DECODE_I2C) {
        if (full && f & DEC_F_START) scpi_out_bytes(o, "S", 1);
        hex2(o, f & DEC_F_ADDR ? v >> 1 : v);
        if (f & DEC_F_ADDR) scpi_out_bytes(o, f & DEC_F_READ ? "R" : "W", 1);
        if (!full) return;
        if (!(f & DEC_F_FRAMING)) scpi_out_bytes(o, f & DEC_F_ACK ? "+" : "-", 1);
        else scpi_out_bytes(o, "!", 1);
        if (f & DEC_F_STOP) scpi_out_bytes(o, "P", 1);
        return;
    }
    if (p == DECODE_WS2812) {
        if (full) {
            scpi_out_int(o, (long)(v >> 24));
            scpi_out_bytes(o, ":", 1);
        }
        hexv(o, v & 0xFFFFFFU, 6);
        if (full && f & DEC_F_PARITY) scpi_out_bytes(o, "?", 1);
        if (full && f & DEC_F_FRAMING) scpi_out_bytes(o, "!", 1);
        return;
    }
    if (p == DECODE_IR) {
        unsigned kind = f >> IR_KIND_SHIFT & 3U, bytes = (f >> IR_BYTES_SHIFT & 3U) + 1U;
        if (f & DEC_F_START) {
            static const char kinds[4][4] = {"NEC", "RPT", "RC5", "RC6"};
            scpi_out_bytes(o, kinds[v & 3U], 3);
            if ((v & 3U) == IR_RC6 && v >> 12 & 7U) {
                scpi_out_bytes(o, "M", 1);
                scpi_out_bytes(o, &"01234567"[v >> 12 & 7U], 1);
            }
            if (v >> 8 & 1U) scpi_out_bytes(o, "T", 1);
        } else if (kind == IR_NEC) {
            hexv(o, f & DEC_F_EXT ? v & 0xFFFFU : v & 0xFFU, f & DEC_F_EXT ? 4 : 2);
            scpi_out_bytes(o, ".", 1);
            hex2(o, v >> 16 & 0xFFU);
        } else if (kind == IR_REPEAT || f & DEC_F_EXT) {  // raw bytes: a short NEC frame, RC-6 past mode 0
            hexv(o, v >> (32U - 8U * bytes), 2 * bytes);
        } else {  // RC-5, RC-6 mode 0: address.command
            hex2(o, v >> 8 & 0xFFU);
            scpi_out_bytes(o, ".", 1);
            hex2(o, v & 0xFFU);
        }
        if (full && f & DEC_F_PARITY) scpi_out_bytes(o, "?", 1);
        if (full && f & DEC_F_FRAMING) scpi_out_bytes(o, "!", 1);
        return;
    }
    if (p == DECODE_MDIO) {
        if (f & DEC_F_ADDR) {
            scpi_out_bytes(o, f & DEC_F_EXT ? "X" : f & DEC_F_READ ? "R" : "W", 1);
            hex2(o, v & 31U);
            scpi_out_bytes(o, ".", 1);
            hex2(o, v >> 8 & 31U);
            if (full && f & DEC_F_EXT) {
                scpi_out_bytes(o, ":", 1);
                scpi_out_bytes(o, &"0123"[v >> 16 & 3U], 1);
            }
        } else {
            hexv(o, v, 4);
            if (full && !(f & DEC_F_ACK)) scpi_out_bytes(o, "-", 1);
        }
        if (full && f & DEC_F_FRAMING) scpi_out_bytes(o, "!", 1);
        return;
    }
    if (p == DECODE_ONEWIRE && f & (DEC_F_START | DEC_F_CMD | DEC_F_STOP)) {
        if (f & DEC_F_START) {
            scpi_out_bytes(o, "RST", 3);
            if (full && !(f & DEC_F_ACK)) scpi_out_bytes(o, "-", 1);
            return;
        }
        scpi_out_bytes(o, f & DEC_F_CMD ? "C" : "CK", f & DEC_F_CMD ? 1 : 2);
        hex2(o, v);
        if (full && f & DEC_F_FRAMING) scpi_out_bytes(o, "!", 1);
        if (full && f & DEC_F_PARITY) scpi_out_bytes(o, "?", 1);
        return;
    }
    if (p == DECODE_MODBUS && f & (DEC_F_ADDR | DEC_F_CMD | DEC_F_STOP)) {
        scpi_out_bytes(o, f & DEC_F_ADDR ? "A" : f & DEC_F_CMD ? "F" : "CK", f & DEC_F_STOP ? 2 : 1);
        hexv(o, v, f & DEC_F_STOP ? 4 : 2);
        if (full && f & (DEC_F_FRAMING | DEC_F_GAP)) scpi_out_bytes(o, "!", 1);
        if (full && f & DEC_F_PARITY) scpi_out_bytes(o, "?", 1);
        return;
    }
    if (p == DECODE_MODBUS && full && f & DEC_F_GAP) {
        hex2(o, v);
        scpi_out_bytes(o, "!", 1);
        if (f & DEC_F_PARITY) scpi_out_bytes(o, "?", 1);
        return;
    }
    if (p == DECODE_LIN && f & (DEC_F_ADDR | DEC_F_STOP)) {
        scpi_out_bytes(o, f & DEC_F_ADDR ? "ID" : "CK", 2);
        hex2(o, f & DEC_F_ADDR ? v & 0x3FU : v);
    } else if (decode_is_uart(p) && radix != DECODE_HEX) {
        radix_byte(o, v & 0xFFU, full);
    } else {
        hex2(o, v);
    }
    if (full && f & DEC_F_FRAMING) scpi_out_bytes(o, "!", 1);
    if (full && f & DEC_F_PARITY) scpi_out_bytes(o, "?", 1);
}

void decode_item_text(char *out, size_t cap, const struct dec_item *it, enum decode_proto p) {
    scpi_out_t o = {.buf = out, .cap = cap - 1};
    format_item(&o, it->value, it->flags, p, true);
    out[o.overflow ? 0 : o.len] = 0;
}

void decode_label_text(char *out, size_t cap, const struct dec_label *l, enum decode_proto p) {
    scpi_out_t o = {.buf = out, .cap = cap - 1};
    format_item(&o, l->value, l->flags, p, false);
    out[o.overflow ? 0 : o.len] = 0;
}

static const char *const proto_names[] = {"OFF", "UART", "I2C", "SPI", "RS232", "RS485", "LIN", "CAN", "MODBUS", "ONEWIRE", "MDIO", "IR", "WS2812", NULL};
static const char *const state_names[] = {"NONE", "OK", "NOSIGNAL", "TIMEOUT", "SLOW", "BUSY"};
static enum decode_proto last_on = DECODE_UART;  // what DEC:STAT ON turns back on

// DEC:DATA:RAW?: the last decode (the scope screen decodes every DECODE_MS while a protocol is on) as a CSV block, one line
// an item: "start,end,value,flags,text" (record samples, hex, decode.h's DEC_F_*, the item as the table shows it).
// Protocol OFF: -221; none since the last settings change (or it timed out): NAN and -230; no signal or too slow: an
// empty block (DEC:RES:RAW? says why).
static int q_data_raw(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (cfg.proto == DECODE_OFF) return ERR_STATE;
    if (!fresh || closed()) {
        scpi_out_str(out, "NAN");
        scpi_error_push(-230);
        return SCPI_OK;
    }
    scpi_out_t t = {.buf = (char *)deep_buffer(), .cap = DEEP_LEN};
    for (unsigned i = 0; i < res.n && st.state == DECODE_OK; i++) {
        const struct dec_item *it = &res.item[i];
        scpi_out_int(&t, it->start);
        scpi_out_bytes(&t, ",", 1);
        scpi_out_int(&t, it->end);
        scpi_out_bytes(&t, ",", 1);
        hexv(&t, it->value, 2);
        scpi_out_bytes(&t, ",", 1);
        scpi_out_int(&t, it->flags);
        scpi_out_bytes(&t, ",", 1);
        format_item(&t, it->value, it->flags, cfg.proto, true);
        scpi_out_bytes(&t, "\n", 1);
    }
    if (t.overflow) return SCPI_ERR_TOO_MUCH_DATA;
    scpi_out_block(out, t.buf, t.len);  // copies the header; the data streams from the record buffer
    return SCPI_OK;
}

// DEC:RES:RAW? -> status,protocol,items, then rate Hz, baud, low, high, low2, high2 (levels in
// counts), overflow (1: more items than DECODE_MAX), inverted (1: CAN read the other way round, run_can). Status: OK,
// NONE (nothing captured yet), NOSIGNAL, SLOW (under 4 samples a bit), TIMEOUT, BUSY.
static int q_result_raw(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, state_names[st.state]);
    scpi_out_bytes(out, ",", 1);
    scpi_out_str(out, proto_names[st.proto]);
    long v[] = {res.n, (long)(st.rate_hz + 0.5), (long)st.baud, st.lv[0].low, st.lv[0].high, st.lv[1].low, st.lv[1].high,
                res.overflow, st.inverted};
    for (unsigned i = 0; i < sizeof v / sizeof v[0]; i++) {
        scpi_out_bytes(out, ",", 1);
        scpi_out_int(out, v[i]);
    }
    return SCPI_OK;
}

// DEC:RES? and DEC:DATA? in OpenOSC's forms (its panel takes no other): 18 fields, and CSV rows under a header, one a
// frame. NAN and -230 without a result, as there. A try that found the buffer busy leaves the last result standing.
static bool has_result(void) { return cfg.proto != DECODE_OFF && fresh; }
static enum decode_state result_state(void) { return st.state == DECODE_BUSY ? done_state : st.state; }
static int no_result(scpi_out_t *out) {
    scpi_out_str(out, "NAN");
    scpi_error_push(-230);
    return SCPI_OK;
}

// status,protocol,events,lost,dropped,overflows,clipped,processed,samples,generation,sequence,time us,origin,fingerprint,
// settings hash,rate numerator,denominator,revision. No signal is a result without events; too slow is its "timing".
SLOW static int q_result(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (!has_result()) return no_result(out);
    enum decode_state s = result_state();
    uint32_t hash = 2166136261U;  // FNV-1a
    for (unsigned i = 0; i < sizeof cfg; i++) hash = (hash ^ ((const uint8_t *)&cfg)[i]) * 16777619U;
    scpi_out_str(out, s == DECODE_SLOW ? "timing" : "done");
    scpi_out_bytes(out, ",", 1);
    scpi_out_str(out, proto_names[st.proto]);
    long n = s == DECODE_OK ? (long)decode_csv_rows(res.item, res.n, st.proto) : 0, len = (long)st.len, k = (long)st.captures;
    long v[] = {n, res.overflow, 0, 0, 0, len, len, k, k, 0, st.trig};
    for (unsigned i = 0; i < sizeof v / sizeof v[0]; i++) {
        scpi_out_bytes(out, ",", 1);
        scpi_out_int(out, v[i]);
    }
    scpi_out_str(out, ",0x00000000,0x");
    hexv(out, hash, 8);
    scpi_out_bytes(out, ",", 1);
    scpi_out_int(out, (long)(st.rate_hz + 0.5));
    scpi_out_str(out, ",1,");
    scpi_out_int(out, k);
    return SCPI_OK;
}

SLOW static int q_data(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (!has_result() || closed()) return no_result(out);
    scpi_out_t t = {.buf = (char *)deep_buffer(), .cap = DEEP_LEN};
    decode_csv(&t, res.item, result_state() == DECODE_OK ? res.n : 0, st.proto, st.rate_hz, st.trig);
    scpi_out_block(out, t.buf, t.len);
    return SCPI_OK;
}

static int s_proto(const scpi_req_t *req) {
    static const char *const canfd[] = {"CANFD", NULL};  // one decoder for CAN and CAN FD, as OpenOSC
    int c = scpi_param_choice(req->params, canfd) == 0 ? DECODE_CAN : scpi_param_choice(req->params, proto_names);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    cfg.proto = (enum decode_proto)c;
    if (c) last_on = cfg.proto;
    return SCPI_OK;
}

static int q_proto(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, proto_names[cfg.proto]);
    return SCPI_OK;
}

static int s_state(const scpi_req_t *req) {
    bool on;
    if (!scpi_param_bool(req->params, &on)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    if (on && cfg.proto == DECODE_OFF) cfg.proto = last_on;
    if (!on && cfg.proto != DECODE_OFF) {
        last_on = cfg.proto;
        cfg.proto = DECODE_OFF;
    }
    return SCPI_OK;
}

static int q_state(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, cfg.proto != DECODE_OFF);
    return SCPI_OK;
}

// --- UART settings -------------------------------------------------------------------------------------

static int s_baud(const scpi_req_t *req) {
    static const char *const autos[] = {"AUTO", NULL};
    long v;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (scpi_param_choice(req->params, autos) == 0) {
        cfg.baud = auto_baud = 0;
        return SCPI_OK;
    }
    if (!scpi_param_long(req->params, &v)) return SCPI_ERR_DATA_TYPE;
    if (v < 50 || v > 10000000) return ERR_RANGE;
    cfg.baud = (uint32_t)v;
    return SCPI_OK;
}

static int q_baud(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (cfg.baud) scpi_out_int(out, (long)cfg.baud);
    else scpi_out_str(out, "AUTO");
    return SCPI_OK;
}

// UART:BITS 5-8 (OpenOSC's 9 -222), UART:STOP 1|2 (1.5 -241)
static int s_frame_num(const scpi_req_t *req) {
    double v;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_number(req->params, &v, NULL)) return SCPI_ERR_DATA_TYPE;
    if (req->ctx) {
        if (v == 1.5) return ERR_HARDWARE;
        if (v != 1 && v != 2) return ERR_RANGE;
        cfg.fmt.stop = (uint8_t)v;
    } else {
        if (v < 5 || v > 8 || v != (double)(int)v) return ERR_RANGE;
        cfg.fmt.bits = (uint8_t)v;
    }
    return SCPI_OK;
}

static int q_frame_num(const scpi_req_t *req, scpi_out_t *out) {
    scpi_out_int(out, req->ctx ? cfg.fmt.stop : cfg.fmt.bits);
    return SCPI_OK;
}

static const char *const parity_names[] = {"NONE", "ODD", "EVEN", "MARK", "SPACe", NULL};  // enum uart_parity, then OpenOSC's

static int s_parity(const scpi_req_t *req) {
    int c = scpi_param_choice(req->params, parity_names);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    if (c > 2) return ERR_HARDWARE;
    cfg.fmt.parity = (enum uart_parity)c;
    return SCPI_OK;
}

static int q_parity(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, parity_names[cfg.fmt.parity]);
    return SCPI_OK;
}

// A choice stored in a uint8_t field (ctx), values 0.. or channels 1-2; replies the short form
struct choice {
    uint8_t *field;
    const char *const *names, *const *replies;
    uint8_t base;
};

static const char *const ch_names[] = {"CHANnel1", "CHANnel2", NULL}, *const ch_replies[] = {"CHAN1", "CHAN2"};
static const char *const pol_names[] = {"NORMal", "INVerted", NULL}, *const pol_replies[] = {"NORM", "INV"};
static const char *const order_names[] = {"MSBFirst", "LSBFirst", NULL}, *const order_replies[] = {"MSBF", "LSBF"};
static const char *const chec_names[] = {"ENHanced", "CLASsic", NULL}, *const chec_replies[] = {"ENH", "CLAS"};
static uint8_t lsb_u8, classic_u8;
static const char *const radix_names[] = {"HEX", "ASCii", "DECimal", NULL}, *const radix_replies[] = {"HEX", "ASC", "DEC"};
static const char *const form_names[] = {"HEX", "ASCii", NULL}, *const form_replies[] = {"HEX", "ASC", "HEX"};  // FORMat's view of the radix: Dec reads as HEX

static int s_choice(const scpi_req_t *req) {
    const struct choice *c = req->ctx;
    int i = scpi_param_choice(req->params, c->names);
    if (i < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    *c->field = (uint8_t)(i + c->base);
    cfg.spi.lsb_first = lsb_u8;
    cfg.lin.classic = classic_u8;
    return SCPI_OK;
}

static int q_choice(const scpi_req_t *req, scpi_out_t *out) {
    const struct choice *c = req->ctx;
    scpi_out_str(out, c->replies[*c->field - c->base]);
    return SCPI_OK;
}

static const struct choice ch_uart = {&cfg.uart_src, ch_names, ch_replies, 1},
                           ch_sda = {&cfg.sda, ch_names, ch_replies, 1}, ch_clk = {&cfg.clk, ch_names, ch_replies, 1},
                           pol = {&cfg.invert, pol_names, pol_replies, 0}, order = {&lsb_u8, order_names, order_replies, 0},
                           pol485 = {&cfg.rs485_inv, pol_names, pol_replies, 0},
                           chec = {&classic_u8, chec_names, chec_replies, 0},
                           radix_c = {&radix, radix_names, radix_replies, 0},
                           form = {&radix, form_names, form_replies, 0};

// DEC:LIN:LENG <id>,<bytes>: data bytes per ID, 0-8 (0: unknown, the response's last byte taken as its checksum)
static int lin_id(const char **p, long *id) {
    char tok[12];
    if (!scpi_param_next(p, tok, sizeof tok)) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_long(tok, id)) return SCPI_ERR_DATA_TYPE;
    return *id < 0 || *id > 63 ? ERR_RANGE : SCPI_OK;
}

static int s_linlen(const scpi_req_t *req) {
    const char *p = req->params;
    char tok[12];
    long id, n;
    int e = lin_id(&p, &id);
    if (e) return e;
    if (!scpi_param_next(&p, tok, sizeof tok)) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_long(tok, &n)) return SCPI_ERR_DATA_TYPE;
    if (n < 0 || n > 8) return ERR_RANGE;
    cfg.lin.len[id] = (uint8_t)n;
    return SCPI_OK;
}

static int q_linlen(const scpi_req_t *req, scpi_out_t *out) {
    const char *p = req->params;
    long id;
    int e = lin_id(&p, &id);
    if (e) return e;
    scpi_out_int(out, cfg.lin.len[id]);
    return SCPI_OK;
}

// DEC:CAN:SOUR CHAN1|CHAN2 (a transceiver's RXD, which is the UART source too) or DIFF (CANH CH1 - CANL CH2)
static const char *const can_names[] = {"CHANnel1", "CHANnel2", "DIFFerential", NULL},
                         *const can_replies[] = {"CHAN1", "CHAN2", "DIFF"};

static int s_cansrc(const scpi_req_t *req) {
    int i = scpi_param_choice(req->params, can_names);
    if (i < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    cfg.can_diff = i == 2;
    if (i < 2) cfg.uart_src = (uint8_t)(i + 1);
    return SCPI_OK;
}

static int q_cansrc(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, can_replies[cfg.can_diff ? 2 : cfg.uart_src - 1]);
    return SCPI_OK;
}

// DEC:CAN:BITR 5000-1000000 or AUTO (ours, as UART's baud)
static int s_canrate(const scpi_req_t *req) {
    static const char *const autos[] = {"AUTO", NULL};
    long v;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (scpi_param_choice(req->params, autos) == 0) {
        cfg.can_rate = 0;
        return SCPI_OK;
    }
    if (!scpi_param_long(req->params, &v)) return SCPI_ERR_DATA_TYPE;
    if (v < 5000 || v > 1000000) return ERR_RANGE;
    if ((uint32_t)v > cfg.can_drate) return ERR_STATE;  // above the data phase's (OpenOSC: -221)
    cfg.can_rate = (uint32_t)v;
    return SCPI_OK;
}

static int q_canrate(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (cfg.can_rate) scpi_out_int(out, (long)cfg.can_rate);
    else scpi_out_str(out, "AUTO");
    return SCPI_OK;
}

// DEC:CAN:SAMP and DEC:CAN:FD:SAMP 10-90 (%, 0.1 steps)
static int set_sp(const scpi_req_t *req, uint16_t *pm) {
    double v;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_number(req->params, &v, NULL)) return SCPI_ERR_DATA_TYPE;
    if (!(v >= 10.0 && v <= 90.0)) return ERR_RANGE;
    *pm = (uint16_t)(v * 10.0 + 0.5);
    return SCPI_OK;
}

static void out_sp(scpi_out_t *out, unsigned pm) {
    char t[8] = {(char)('0' + pm / 100), (char)('0' + pm / 10 % 10), '.', (char)('0' + pm % 10), 0};
    scpi_out_str(out, t);
}

static int s_cansp(const scpi_req_t *req) { return set_sp(req, &cfg.can_sp); }
static int s_candsp(const scpi_req_t *req) { return set_sp(req, &cfg.can_dsp); }
static int q_cansp(const scpi_req_t *req, scpi_out_t *out) { return (void)req, out_sp(out, cfg.can_sp), SCPI_OK; }
static int q_candsp(const scpi_req_t *req, scpi_out_t *out) { return (void)req, out_sp(out, cfg.can_dsp), SCPI_OK; }

// DEC:CAN:FD:BITR 5000-10000000, the data phase of FD frames with BRS; not below a set nominal rate (-221, as OpenOSC)
static int s_candrate(const scpi_req_t *req) {
    long v;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_long(req->params, &v)) return SCPI_ERR_DATA_TYPE;
    if (v < 5000 || v > 10000000) return ERR_RANGE;
    if ((uint32_t)v < cfg.can_rate) return ERR_STATE;
    cfg.can_drate = (uint32_t)v;
    return SCPI_OK;
}

static int q_candrate(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, (long)cfg.can_drate);
    return SCPI_OK;
}

// DEC:RS485:SOUR DIFF (CH1 - CH2) or a receiver's RO on CHAN1/2, which is the UART source too (as OpenOSC's)
static const char *const rs485_names[] = {"DIFFerential", "CHANnel1", "CHANnel2", NULL},
                         *const rs485_replies[] = {"DIFF", "CHAN1", "CHAN2"};

static int s_rs485src(const scpi_req_t *req) {
    int i = scpi_param_choice(req->params, rs485_names);
    if (i < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    cfg.rs485_rx = i != 0;
    if (i) cfg.uart_src = (uint8_t)i;
    return SCPI_OK;
}

static int q_rs485src(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, rs485_replies[cfg.rs485_rx ? cfg.uart_src : 0]);
    return SCPI_OK;
}

static int s_spimode(const scpi_req_t *req) {
    long v;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_long(req->params, &v)) return SCPI_ERR_DATA_TYPE;
    if (v < 0 || v > 3) return ERR_RANGE;
    cfg.spi.mode = (uint8_t)v;
    return SCPI_OK;
}

static int q_spimode(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, cfg.spi.mode);
    return SCPI_OK;
}

// Every setting command marks the last result stale (DEC:DATA? waits for the next decode)
#define SET(fn)                                         \
    SLOW static int fn##_stale(const scpi_req_t *req) {      \
        int e = fn(req);                                \
        if (!e) stale();                                \
        return e;                                       \
    }
SET(s_state)
SET(s_proto)
SET(s_baud)
SET(s_frame_num)
SET(s_parity)
SET(s_choice)
SET(s_spimode)
SET(s_rs485src)
SET(s_linlen)
SET(s_cansrc)
SET(s_canrate)
SET(s_cansp)
SET(s_candrate)
SET(s_candsp)

static const scpi_cmd_t cmds[] = {
    {":DECode:STATe", s_state_stale, q_state, NULL},
    {":DECode:PROTocol", s_proto_stale, q_proto, NULL},
    {":DECode:RESult", NULL, q_result, NULL},
    {":DECode:DATA", NULL, q_data, NULL},
    {":DECode:RESult:RAW", NULL, q_result_raw, NULL},
    {":DECode:DATA:RAW", NULL, q_data_raw, NULL},
    {":DECode:UART:SCAN", au_scpi_set, NULL, NULL},
    {":DECode:UART:SCAN:STATus", NULL, au_scpi_query, NULL},
    {":DECode:UART:SCAN:RESult", NULL, au_scpi_query, (void *)1},
    {":DECode:UART:SCAN:DETails", NULL, au_scpi_query, (void *)2},
    {":DECode:UART:SCAN:DATA", NULL, au_scpi_query, (void *)3},
    {":DECode:UART:SCAN:APPLy", au_scpi_set, NULL, (void *)2},
    {":DECode:UART:SCAN:ABORt", au_scpi_set, NULL, (void *)1},
    {":DECode:UART:BAUD", s_baud_stale, q_baud, NULL},
    {":DECode:UART:BITS", s_frame_num_stale, q_frame_num, NULL},
    {":DECode:UART:PARity", s_parity_stale, q_parity, NULL},
    {":DECode:UART:STOP", s_frame_num_stale, q_frame_num, (void *)1},
    {":DECode:UART:POLarity", s_choice_stale, q_choice, (void *)&pol},
    {":DECode:UART:RADix", s_choice, q_choice, (void *)&radix_c},
    {":DECode:UART:SOURce", s_choice_stale, q_choice, (void *)&ch_uart},
    {":DECode:UART:FORMat", s_choice, q_choice, (void *)&form},  // the screen only: the last result stays
    {":DECode:I2C:SDA", s_choice_stale, q_choice, (void *)&ch_sda},
    {":DECode:SPI:SCLK", s_choice_stale, q_choice, (void *)&ch_clk},
    {":DECode:SPI:MODE", s_spimode_stale, q_spimode, NULL},
    {":DECode:SPI:BITOrder", s_choice_stale, q_choice, (void *)&order},
    {":DECode:RS485:SOURce", s_rs485src_stale, q_rs485src, NULL},
    {":DECode:RS485:POLarity", s_choice_stale, q_choice, (void *)&pol485},
    {":DECode:LIN:BAUD", s_baud_stale, q_baud, NULL},  // UART's baud: one setting
    {":DECode:LIN:SOURce", s_choice_stale, q_choice, (void *)&ch_uart},
    {":DECode:LIN:CHECksum", s_choice_stale, q_choice, (void *)&chec},
    {":DECode:LIN:LENGth", s_linlen_stale, q_linlen, NULL},
    {":DECode:CAN:SOURce", s_cansrc_stale, q_cansrc, NULL},
    {":DECode:CAN:BITRate", s_canrate_stale, q_canrate, NULL},
    {":DECode:CAN:SAMPlepoint", s_cansp_stale, q_cansp, NULL},
    {":DECode:CAN:FD:BITRate", s_candrate_stale, q_candrate, NULL},
    {":DECode:CAN:FD:SAMPlepoint", s_candsp_stale, q_candsp, NULL},
};

void decode_scpi_register(void) { SCPI_REGISTER(cmds); }
