#include "gen.h"

#include "cal.h"
#include "fpga.h"
#include "genuser.h"
#include "genwave.h"
#include "log.h"
#include "model.h"

// Registers (docs/re/fpga-registers.md, "Signal generator"); sequence checked on the scope
// with tools/gentest.py: 83 = 1, table into 84, 8C-8E = 0, step 80-82, 54/5B/56, 8B = 0, then 90/B8.
enum {
    GEN_STEP = 0x80,      // 80-82: phase step = f * 2^48 / 125 MHz, low half first
    GEN_TABLE_RST = 0x83,
    GEN_TABLE = 0x84,     // 14-bit unsigned values, 8192 of them
    GEN_ENGINE = 0x8B,    // 0 table, 1 square, 2 ramp, 3 pulse
    GEN_ON = 0x90,
    GEN_OFF = 0xB8,       // always the complement of GEN_ON
    GEN_RANGE = 0x54,
    GEN_AMP = 0x5B,
    GEN_OFFSET = 0x56,
};
#define TABLE_LEN 8192
// Stock's values on this unit at 1 Vpp, 0 V (both output states): FALLBACK if the record's generator part is bad
#define FB_RANGE 0x0A8Cu
#define FB_AMP 0x29BEu
#define FB_OFFSET 0x1B0Bu

static bool on, loaded, cal_ok, absent;
static enum gen_shape shape = GEN_SINE;
static int symmetry = 100, duty = 50, arb = GENWAVE_STAIR_UP;
static double freq = 1000.0;
static long amp_mv = 1000, off_mv = 0;  // stock's saved 1 Vpp, 0 V; frequency ours (stock: 100 kHz square)
static double over;  // :DEBug:GEN:FREQuency: the sine's frequency past GEN_FREQ_MAX_HZ, 0 = none; never saved
static unsigned load_ohm;  // 0 High-Z, else 50: amplitude and offset are at the load, as stock's (080182E4)
static bool user;          // GEN_ARB plays the host's table (genuser.c), not the library shape; never saved
static uint32_t srate = GENUSER_RATE_DEFAULT;  // that table's samples a second (OpenOSC's SOUR:ARB:SRAT); never saved

// mV at the load to mV open-circuit: Gen Out is a 50 ohm source (stock's trunc(mv / (R / (R + 50))))
static long open_mv(long mv) { return load_ohm ? (long)((long long)mv * (load_ohm + 50) / load_ohm) : mv; }
static long at_load_mv(long open) { return load_ohm ? (long)((long long)open * load_ohm / (load_ohm + 50)) : open; }

static void write_levels(bool out_on);
static void write_output(bool want);

// Output off and the 0 V levels at boot: after a power-up the offset DAC otherwise sat at its reset
// value and Gen Out showed about +3.5 V DC with the output "off" (measured 2026-11-29).
void gen_init(void) {
    cal_ok = !(cal_check(CAL_REC) & CAL_BAD_GEN);
    struct model m;
    model_parse(CAL_REC, &m);
    absent = !m.gen;
    if (absent) log_printf("gen: not fitted on this model (%s)", m.name);
    else if (!cal_ok) log_printf("gen: record implausible: FALLBACK to stock's 1 Vpp, 0 V values only");
    write_output(false);
    write_levels(false);
}

bool gen_present(void) { return !absent; }

static bool user_plays(void) { return shape == GEN_ARB && user && genuser_points(); }
static double fnow(void) { return over > 0 ? over : user_plays() ? (double)srate / genuser_points() : freq; }

static void load_sine(void) {
    // Rotation recurrence instead of sin(): one step of 2*pi/8192, renormalised every 1024 points.
    const double c = 0.99999970586288223, s = 7.6699031874270453e-4;
    double x = 1.0, y = 0.0;
    fpga_write(GEN_TABLE_RST, 1);
    volatile uint16_t *t = fpga_reg(GEN_TABLE);
    for (int i = 0; i < TABLE_LEN; i++) {
        int v = (int)(8192.0 - 8191.0 * y + 0.5);  // always 1..16383, so +0.5 rounds
        *t = (uint16_t)(v < 0 ? 0 : v > 0x3FFF ? 0x3FFF : v);  // starts at 0x2000, goes down first as stock
        double nx = x * c - y * s, ny = x * s + y * c;
        x = nx;
        y = ny;
        if ((i & 1023) == 1023) {
            double r = 1.5 - 0.5 * (x * x + y * y);  // one Newton step keeps the radius at 1
            x *= r;
            y *= r;
        }
    }
    for (int r = 0x8C; r <= 0x8E; r++) fpga_write((uint8_t)r, 0);
    loaded = true;
}

// Square as stock: 2296 low, an 1800-step rise, 2296 high, an 1800-step fall (fpga-registers.md, "Table shapes")
static void load_square(void) {
    fpga_write(GEN_TABLE_RST, 1);
    volatile uint16_t *t = fpga_reg(GEN_TABLE);
    for (int i = 0; i < 2296; i++) *t = 0;
    for (int i = 0; i < 1800; i++) *t = (uint16_t)((i * 0x3FFF + 900) / 1800);
    for (int i = 0; i < 2296; i++) *t = 0x3FFF;
    for (int i = 0; i < 1800; i++) *t = (uint16_t)(0x3FFF - (i * 0x3FFF + 900) / 1800);
    loaded = true;
}

// Ramp as stock: 8191 points, a fall for (100 - symmetry) % of the period, then the rise
static void load_ramp(void) {
    const int n = 8191, fall = n * (100 - symmetry) / 100, rise = n - fall;
    fpga_write(GEN_TABLE_RST, 1);
    volatile uint16_t *t = fpga_reg(GEN_TABLE);
    for (int i = 0; i < fall; i++) *t = (uint16_t)(0x3FFF - (long)i * 0x3FFF / fall);
    for (int i = 0; i < rise; i++) *t = (uint16_t)((long)i * 0x3FFF / (rise > 1 ? rise - 1 : 1));
    for (int r = 0x8C; r <= 0x8E; r++) fpga_write((uint8_t)r, 0);
    loaded = true;
}

// Pulse as stock: rise edge, high, fall edge, low in one 8192-entry period. Our edges are 20 ns, from 5 MHz 10 % of the
// period, never under 10 ns: shorter ones snap to the DAC's 8 ns grid (1.6 ns jitter at 8 MHz; measured 2026-12-02).
static void load_pulse(int pct) {
    double es = 20e-9;
    if (es > 0.1 / freq) es = 0.1 / freq;
    if (es < 10e-9) es = 10e-9;
    int edge = (int)(8192.0 * freq * es + 0.5);
    if (edge < 1) edge = 1;
    int high = (int)(8192L * pct / 100) - edge;
    if (high < 0) high = 0;
    if (high > 8192 - 2 * edge) high = 8192 - 2 * edge;  // the four parts always fill exactly 8192 entries
    int low = 8192 - 2 * edge - high;
    fpga_write(GEN_TABLE_RST, 1);
    volatile uint16_t *t = fpga_reg(GEN_TABLE);
    for (int i = 0; i < edge; i++) *t = (uint16_t)((long)(i + 1) * 0x3FFF / (edge + 1));
    for (int i = 0; i < high; i++) *t = 0x3FFF;
    for (int i = 0; i < edge; i++) *t = (uint16_t)(0x3FFF - (long)(i + 1) * 0x3FFF / (edge + 1));
    for (int i = 0; i < low; i++) *t = 0;
    for (int r = 0x8C; r <= 0x8E; r++) fpga_write((uint8_t)r, 0);
    loaded = true;
}

// A library shape, computed point by point (genwave.c)
static void load_arb(void) {
    fpga_write(GEN_TABLE_RST, 1);
    volatile uint16_t *t = fpga_reg(GEN_TABLE);
    for (int i = 0; i < TABLE_LEN; i++) *t = (uint16_t)(genwave_value(arb, (float)i / TABLE_LEN) * 0x3FFF + 0.5f);
    for (int r = 0x8C; r <= 0x8E; r++) fpga_write((uint8_t)r, 0);
    loaded = true;
}

// The host's table, each code held for its share of the period (genuser.c)
static void load_user(void) {
    const uint16_t *c = genuser_codes();
    unsigned n = genuser_points();
    fpga_write(GEN_TABLE_RST, 1);
    volatile uint16_t *t = fpga_reg(GEN_TABLE);
    for (unsigned i = 0; i < TABLE_LEN; i++) *t = genuser_entry(c, n, i);
    for (int r = 0x8C; r <= 0x8E; r++) fpga_write((uint8_t)r, 0);
    loaded = true;
}

// Ours: square from here up is the pulse table at 50 % on the DDS (exact; stock's engine rounds its half period to
// 8 ns, -3.8 % at 5 MHz). Below, stock's engine keeps 25 ns edges with under 0.01 % error (measured 2026-12-02).
#define SQUARE_TABLE_HZ 10e3

static bool square_by_table(void) { return shape == GEN_SQUARE && freq >= SQUARE_TABLE_HZ; }

static void load_shape(void) {
    if (shape == GEN_SQUARE && !square_by_table()) load_square();
    else if (shape == GEN_SQUARE || shape == GEN_PULSE) load_pulse(shape == GEN_SQUARE ? 50 : duty);
    else if (shape == GEN_RAMP) load_ramp();
    else if (user_plays()) load_user();
    else if (shape == GEN_ARB) load_arb();
    else load_sine();
}

static uint16_t engine(void) {  // 0 table, 1 square, 2 ramp, 3 pulse
    return square_by_table() ? 3 : shape == GEN_ARB ? 0 : (uint16_t)shape;
}

static void write48(uint8_t reg, uint64_t v) {
    fpga_write(reg, (uint16_t)v);
    fpga_write((uint8_t)(reg + 1), (uint16_t)(v >> 16));
    fpga_write((uint8_t)(reg + 2), (uint16_t)(v >> 32));
}

static void write_step(void) {
    if (shape == GEN_SQUARE && !square_by_table()) {
        // Fixed step through the edge table; the half period in 8 ns steps sets the frequency.
        // 125 MHz / (2f) - 10 matches stock's F41A at 1 kHz and 0267 at 100 kHz.
        write48(GEN_STEP, 0x0E38E38E38E3ULL);
        long half = (long)(125e6 / (2.0 * freq) + 0.5) - 10;  // the override is sine only
        if (half < 1) half = 1;
        write48(0x85, (uint64_t)half);
        write48(0x88, (uint64_t)half);
        return;
    }
    write48(GEN_STEP, (uint64_t)(fnow() * 2251799.8136852480 + 0.5));  // 2^48 / 125e6
}

// Stock's one writer of 54, 5B, 56 (0801E554); 56 holds the 0 V code while the output is off
static void write_levels(bool out_on) {
    struct cal_gen g = {FB_RANGE, FB_AMP, FB_OFFSET, 1, 1000, 0};
    long lo = cal_ok ? cal_gen_floor_mv(CAL_REC) : 0, a = open_mv(amp_mv);  // the record is open-circuit Vpp
    if (cal_ok) cal_gen(CAL_REC, a < lo ? lo : a, open_mv(off_mv), fnow(), 0, out_on, &g);
    if (a < lo) {  // below the table stock gives its first point; the DAC scales with the amplitude (its line meets 0)
        g.r5b = (uint16_t)((uint32_t)g.r5b * (uint32_t)a / (uint32_t)lo);
        g.amp_mv = a;
    }
    fpga_write(GEN_RANGE, g.r54);
    fpga_write(GEN_AMP, g.r5b);
    fpga_write(GEN_OFFSET, g.r56);
    log_printf("gen: %ld mVpp %ld mV at %s %lu Hz output %s: 54=%04X 5B=%04X 56=%04X%s", amp_mv, off_mv,
               load_ohm ? "50 ohm" : "High-Z", (unsigned long)fnow(), out_on ? "on" : "off", g.r54, g.r5b, g.r56,
               cal_ok ? "" : " (FALLBACK)");
}

static void write_output(bool want) {
    if (absent) want = false;
    fpga_write(GEN_ON, want ? 1 : 0);
    fpga_write(GEN_OFF, want ? 0 : 1);
    on = want;
    log_printf("gen: output %s", want ? "ON" : "off");
}

double gen_freq_max(enum gen_shape s) {
    return s == GEN_SINE ? GEN_FREQ_MAX_HZ : s == GEN_RAMP || s == GEN_ARB ? 1e6 : 10e6;  // square above 10 kHz: pulse table
}

double gen_freq_clamp(double hz) { return hz > gen_freq_max(shape) ? gen_freq_max(shape) : hz; }

static void set_shape(enum gen_shape s) {
    shape = s;
    over = 0;
    if (freq > gen_freq_max(s)) freq = gen_freq_max(s);  // ours: stock's behaviour here isn't known
}

bool gen_load(enum gen_shape s, bool out) {
    static const char *const names[] = {"sine", "square", "ramp", "pulse", "library"};
    if (s > GEN_ARB) return false;
    set_shape(s);
    load_shape();
    write_step();
    write_levels(out);
    fpga_write(GEN_ENGINE, engine());
    write_output(out);
    log_printf("gen: shape %s%s%s", names[s], s == GEN_ARB ? " " : "",
               user_plays() ? "user table" : s == GEN_ARB ? genwave_names[arb] : "");
    return true;
}

bool gen_shape(enum gen_shape s) { return gen_load(s, true); }

bool gen_select_shape(enum gen_shape s) {
    if (s > GEN_ARB) return false;
    if (loaded) return gen_load(s, on);
    set_shape(s);  // loaded by the first gen_output(true)
    return true;
}

// Test source for serial decode: the table holds 8N1 frames of text plus idle, repeated at baud / bits.
// Not a stock feature; levels are the table's full scale (idle high), so set amplitude/offset for logic levels.
bool gen_uart(const char *text, long baud) {
    int n = 0;
    while (text[n] && n < 64) n++;
    if (n == 0 || baud < 50 || baud > 1000000) return false;
    int bits = n * 10 + 12;  // 12 idle bits after the text, so a decoder can find the frame start
    double f = (double)baud / bits;
    if (f > GEN_FREQ_MAX_HZ) return false;
    fpga_write(GEN_TABLE_RST, 1);
    volatile uint16_t *t = fpga_reg(GEN_TABLE);
    for (int i = 0; i < TABLE_LEN; i++) {
        int bit = i * bits / TABLE_LEN, ch = bit / 10, pos = bit % 10, level = 1;
        if (ch < n) level = pos == 0 ? 0 : pos == 9 ? 1 : ((unsigned char)text[ch] >> (pos - 1)) & 1;
        *t = level ? 0x3FFF : 0;
    }
    for (int r = 0x8C; r <= 0x8E; r++) fpga_write((uint8_t)r, 0);
    loaded = true;
    shape = GEN_SINE;  // table engine; reported as the arbitrary table it is
    over = 0;
    freq = f;
    write_step();
    write_levels(true);
    fpga_write(GEN_ENGINE, 0);
    write_output(true);
    log_printf("gen: UART test signal, %d bytes at %ld baud, table repeats at %ld mHz", n, baud, (long)(f * 1000));
    return true;
}

bool gen_set_duty(int pct) {
    if (pct < 1 || pct > 99) return false;
    duty = pct;
    if (loaded && shape == GEN_PULSE) load_pulse(duty);
    return true;
}

int gen_duty(void) { return duty; }

// GEN_ARB's table again, with its frequency and the levels' flatness at it
static void reload_arb(void) {
    if (!loaded || shape != GEN_ARB) return;
    load_shape();
    write_step();
    write_levels(on);
    fpga_write(GEN_ENGINE, 0);  // as the ramp's reload
    if (user_plays()) log_printf("gen: user table, %u points at %lu S/s", genuser_points(), (unsigned long)srate);
    else log_printf("gen: library shape %s", genwave_names[arb]);
}

bool gen_set_arb(int w) {
    if (w < 0 || w >= GENWAVE_COUNT) return false;
    arb = w;
    user = false;
    reload_arb();
    return true;
}

int gen_arb(void) { return arb; }

bool gen_set_user(void) {
    if (!genuser_points()) return false;
    user = true;
    reload_arb();
    return true;
}

bool gen_user(void) { return user; }

void gen_user_loaded(void) {
    user = true;
    reload_arb();
}

bool gen_set_srate(double sps) {
    if (!genuser_rate_ok(sps)) return false;
    srate = (uint32_t)sps;
    if (loaded && user_plays()) {
        write_step();
        write_levels(on);
    }
    return true;
}

uint32_t gen_srate(void) { return srate; }

// OpenOSC's SOUR:FREQ under AWG: the rate that repeats the table at HZ, round(hz x points)
bool gen_set_out_freq(double hz) {
    if (!user_plays()) return gen_set_freq(hz);
    double r = hz * genuser_points();
    return r > 0 && r < 4294967295.0 && gen_set_srate((double)(uint32_t)(r + 0.5));
}

enum gen_shape gen_shape_now(void) { return shape; }

bool gen_set_symmetry(int pct) {
    if (pct < 0 || pct > 100) return false;
    symmetry = pct;
    if (loaded && shape == GEN_RAMP) {
        load_ramp();
        fpga_write(GEN_ENGINE, 2);
    }
    return true;
}

int gen_symmetry(void) { return symmetry; }

bool gen_set_freq(double hz) {
    if (!(hz > 0 && hz <= gen_freq_max(shape))) return false;
    freq = hz;
    over = 0;
    if (loaded) {
        if (shape == GEN_PULSE || shape == GEN_SQUARE) load_shape();  // edges follow f; square may change engine
        write_step();
        write_levels(on);  // flatness follows the frequency
        if (shape == GEN_SQUARE) fpga_write(GEN_ENGINE, engine());
    }
    return true;
}

// Debug only (:DEBug:GEN:FREQuency): a loaded sine above the normal limit. The setting, the menus and the saved
// record keep their own frequency, and any normal frequency or shape change ends it.
bool gen_debug_freq(double hz) {
    if (!(hz > 0 && hz <= GEN_FREQ_DEBUG_MAX_HZ) || !loaded || shape != GEN_SINE) return false;
    over = hz > GEN_FREQ_MAX_HZ ? hz : 0;
    if (over == 0) freq = hz;
    write_step();
    write_levels(on);
    return true;
}

double gen_debug_freq_now(void) { return over; }

long gen_amp_max_mv(void) { return at_load_mv(GEN_AMP_MAX_MV); }
long gen_offset_max_mv(void) { return at_load_mv(GEN_OFFSET_MAX_MV); }

bool gen_set_amplitude(long mv) {
    if (mv < GEN_AMP_MIN_MV || mv > gen_amp_max_mv() || (!cal_ok && mv != 1000)) return false;
    amp_mv = mv;
    if (loaded) write_levels(on);
    return true;
}

bool gen_set_offset(long mv) {
    if (mv < -gen_offset_max_mv() || mv > gen_offset_max_mv() || (!cal_ok && mv != 0)) return false;
    off_mv = mv;
    if (loaded) write_levels(on);
    return true;
}

// The figures stay as set, as stock's (the output follows); what the new load can't give is cut to its limit
bool gen_set_load(unsigned ohm) {
    if ((ohm != 0 && ohm != 50) || (!cal_ok && ohm)) return false;
    load_ohm = ohm;
    if (amp_mv > gen_amp_max_mv()) amp_mv = gen_amp_max_mv();
    if (off_mv > gen_offset_max_mv()) off_mv = gen_offset_max_mv();
    if (off_mv < -gen_offset_max_mv()) off_mv = -gen_offset_max_mv();
    if (loaded) write_levels(on);
    return true;
}

unsigned gen_load_ohm(void) { return load_ohm; }

// Stock switches only 90/B8 and leaves 56 at the code of its last write; here 56 follows the output state
void gen_output(bool want) {
    if (want && !loaded) {
        gen_shape(shape);  // the shape chosen so far, sine at first
        return;
    }
    if (want) {
        write_levels(true);
        write_output(true);
    } else {
        write_output(false);
        if (loaded) write_levels(false);
    }
}

bool gen_is_on(void) { return on; }
bool gen_levels_fixed(void) { return !cal_ok; }
double gen_freq(void) { return freq; }
double gen_out_freq(void) { return fnow(); }
long gen_amplitude_mv(void) { return amp_mv; }
long gen_offset_mv(void) { return off_mv; }
